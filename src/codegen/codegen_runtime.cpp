// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the runtime support functions emitted into each module
// not:       function body lowering
// pass:      codegen
// concept:   LLVM code generation

#include "codegen/codegen_internal.hpp"

#include <algorithm>
#include <cassert>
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

  void Generator::create_runtime() {
    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    llvm::Type* void_type = llvm::Type::getVoidTy(context_);
    auto* printf_type =
        llvm::FunctionType::get(llvm::Type::getInt32Ty(context_),
                                {llvm::PointerType::getUnqual(context_)}, true);
    printf_ = module_->getOrInsertFunction("printf", printf_type);
    // abort() does not flush stdio, so the reporting hooks flush before terminating;
    // printf is block-buffered whenever stdout is a pipe (CI captures it that way).
    fflush_ = module_->getOrInsertFunction(
        "fflush", llvm::FunctionType::get(llvm::Type::getInt32Ty(context_),
                                          {llvm::PointerType::getUnqual(context_)}, false));
    abort_ = module_->getOrInsertFunction(
        "abort", llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false));
    malloc_ = module_->getOrInsertFunction(
        "malloc", llvm::FunctionType::get(llvm::PointerType::getUnqual(context_),
                                          {llvm::Type::getInt64Ty(context_)}, false));
    free_ = module_->getOrInsertFunction(
        "free", llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                        {llvm::PointerType::getUnqual(context_)}, false));
    memset_ = module_->getOrInsertFunction(
        "memset", llvm::FunctionType::get(llvm::PointerType::getUnqual(context_),
                                          {llvm::PointerType::getUnqual(context_),
                                           llvm::Type::getInt32Ty(context_),
                                           llvm::Type::getInt64Ty(context_)},
                                          false));
    memcmp_ = module_->getOrInsertFunction(
        "memcmp", llvm::FunctionType::get(llvm::Type::getInt32Ty(context_),
                                          {llvm::PointerType::getUnqual(context_),
                                           llvm::PointerType::getUnqual(context_),
                                           llvm::Type::getInt64Ty(context_)},
                                          false));

    // Allocation layout (runtime-abi.md §4): the payload is what callers see; the allocator
    // keeps a header in front of it so `muc_rt_free` needs no size. Debug builds add a magic
    // word and 16-byte 0xFD redzones that are validated on free.
    constexpr std::uint64_t kReleaseHeader = 8;
    constexpr std::uint64_t kDebugHeader = 32;
    constexpr std::uint64_t kDebugLead = 16;   // redzone between header and payload
    constexpr std::uint64_t kDebugTrail = 16;  // redzone after the payload
    constexpr std::uint64_t kDebugMagic = 0x4D554C414E524331ULL;
    const std::uint64_t header_bytes =
        debug_allocator_ ? kDebugHeader + kDebugLead : kReleaseHeader;
    const std::uint64_t trailer_bytes = debug_allocator_ ? kDebugTrail : 0;
    const std::uint64_t min_align = debug_allocator_ ? 16 : 8;
    // Poison/redzone fills: 0xFD marks uninitialized redzone byte, 0xDD marks freed payload.
    constexpr std::uint32_t kRedzoneByte = 0xFD;
    constexpr std::uint32_t kPoisonByte = 0xDD;
    // Freed debug payloads are quarantined instead of returned to the C allocator: the last
    // kQuarantineSlots frees keep their header (with the cleared magic) intact, which turns a
    // second free into a deterministic report. Oversized payloads skip the quarantine so the
    // retained memory stays bounded (256 * 4 KiB = 1 MiB).
    constexpr std::uint64_t kQuarantineSlots = 256;
    constexpr std::uint64_t kQuarantineMask = kQuarantineSlots - 1;
    constexpr std::uint64_t kQuarantineMaxPayload = 4096;
    // Leak accounting: live payload count and bytes are adjusted atomically on every
    // alloc/free; the process reports whatever is still live from an atexit handler.
    llvm::GlobalVariable* live_count = nullptr;
    llvm::GlobalVariable* live_bytes = nullptr;
    llvm::GlobalVariable* atexit_registered = nullptr;
    llvm::Function* leak_report = nullptr;
    llvm::FunctionCallee atexit_fn;
    if (debug_allocator_) {
      llvm::ArrayType* redzone_type = llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), 16);
      std::vector<llvm::Constant*> bytes(
          16, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), kRedzoneByte));
      redzone_ = new llvm::GlobalVariable(
          *module_, redzone_type, true, llvm::GlobalValue::PrivateLinkage,
          llvm::ConstantArray::get(redzone_type, bytes), "muc_rt_redzone");
      llvm::ArrayType* ring_type = llvm::ArrayType::get(ptr, kQuarantineSlots);
      quarantine_ring_ = new llvm::GlobalVariable(
          *module_, ring_type, false, llvm::GlobalValue::InternalLinkage,
          llvm::ConstantAggregateZero::get(ring_type), "muc_rt_quarantine");
      quarantine_index_ = new llvm::GlobalVariable(
          *module_, llvm::Type::getInt64Ty(context_), false,
          llvm::GlobalValue::InternalLinkage,
          llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
          "muc_rt_quarantine_index");
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
      live_count = new llvm::GlobalVariable(
          *module_, i64, false, llvm::GlobalValue::InternalLinkage,
          llvm::ConstantInt::get(i64, 0), "muc_rt_live_allocations");
      live_bytes = new llvm::GlobalVariable(
          *module_, i64, false, llvm::GlobalValue::InternalLinkage,
          llvm::ConstantInt::get(i64, 0), "muc_rt_live_bytes");
      atexit_registered = new llvm::GlobalVariable(
          *module_, i8, false, llvm::GlobalValue::InternalLinkage,
          llvm::ConstantInt::get(i8, 0), "muc_rt_atexit_registered");
      leak_report = llvm::Function::Create(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false),
          llvm::Function::ExternalLinkage, "muc_rt_leak_report", *module_);
      {
        llvm::BasicBlock* entry =
            llvm::BasicBlock::Create(context_, "entry", leak_report);
        llvm::BasicBlock* report =
            llvm::BasicBlock::Create(context_, "report", leak_report);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", leak_report);
        llvm::IRBuilder<> builder(entry);
        llvm::Value* pending = builder.CreateLoad(i64, live_count);
        builder.CreateCondBr(builder.CreateICmpNE(pending, llvm::ConstantInt::get(i64, 0)),
                             report, done);
        builder.SetInsertPoint(report);
        llvm::Value* bytes = builder.CreateLoad(i64, live_bytes);
        builder.CreateCall(
            printf_, {string_literal("muc: debug allocator: %lld bytes leaked in %lld "
                                     "allocation(s)\n"),
                      bytes, pending});
        builder.CreateBr(done);
        builder.SetInsertPoint(done);
        builder.CreateRetVoid();
      }
      atexit_fn = module_->getOrInsertFunction(
          "atexit", llvm::FunctionType::get(llvm::Type::getInt32Ty(context_),
                                            {llvm::PointerType::getUnqual(context_)},
                                            false));
      // atexit handlers run LIFO: register the leak report before any unit cleanup so it
      // runs after them. Otherwise the first allocation in user code registers it after
      // the cleanup handlers and reports unit objects as leaked before they are released.
      leak_report_register_ = llvm::Function::Create(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false),
          llvm::Function::ExternalLinkage, "muc_rt_register_leak_report", *module_);
      {
        llvm::BasicBlock* entry = llvm::BasicBlock::Create(
            context_, "entry", leak_report_register_);
        llvm::BasicBlock* register_block = llvm::BasicBlock::Create(
            context_, "register", leak_report_register_);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(
            context_, "done", leak_report_register_);
        llvm::IRBuilder<> builder(entry);
        llvm::Value* was_registered = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Xchg, atexit_registered,
            llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1),
            llvm::MaybeAlign(1), llvm::AtomicOrdering::Monotonic);
        builder.CreateCondBr(
            builder.CreateICmpEQ(was_registered,
                                 llvm::ConstantInt::get(
                                     llvm::Type::getInt8Ty(context_), 0)),
            register_block, done);
        builder.SetInsertPoint(register_block);
        builder.CreateCall(atexit_fn, {leak_report});
        builder.CreateBr(done);
        builder.SetInsertPoint(done);
        builder.CreateRetVoid();
      }
    }

    auto* alloc_type = llvm::FunctionType::get(
        llvm::PointerType::getUnqual(context_),
        {llvm::Type::getInt64Ty(context_), llvm::Type::getInt64Ty(context_)}, false);
    auto build_alloc = [&](const char* name, bool zero_payload) -> llvm::Function* {
      llvm::Function* alloc = llvm::Function::Create(
          alloc_type, llvm::Function::ExternalLinkage, name, *module_);
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
      const auto c64 = [&](std::uint64_t value) {
        return llvm::ConstantInt::get(i64, value);
      };
      llvm::BasicBlock* entry = llvm::BasicBlock::Create(context_, "entry", alloc);
      llvm::BasicBlock* overflow =
          llvm::BasicBlock::Create(context_, "overflow", alloc);
      llvm::BasicBlock* alloc_block =
          llvm::BasicBlock::Create(context_, "alloc", alloc);
      llvm::BasicBlock* build = llvm::BasicBlock::Create(context_, "build", alloc);
      llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", alloc);
      llvm::IRBuilder<> builder(entry);
      llvm::Value* size = alloc->getArg(0);
      llvm::Value* align = alloc->getArg(1);
      align = builder.CreateSelect(builder.CreateICmpULT(align, c64(min_align)),
                                   c64(min_align), align);
      llvm::Value* extra = builder.CreateAdd(
          align, c64(header_bytes + trailer_bytes));
      llvm::Value* total = builder.CreateAdd(size, extra);
      builder.CreateCondBr(builder.CreateICmpULT(total, extra), overflow, alloc_block);
      builder.SetInsertPoint(overflow);
      builder.CreateBr(done);
      builder.SetInsertPoint(alloc_block);
      llvm::Value* raw = builder.CreateCall(malloc_, {total});
      llvm::Value* raw_null = builder.CreateICmpEQ(
          raw, llvm::ConstantPointerNull::get(
                   llvm::cast<llvm::PointerType>(llvm::PointerType::getUnqual(context_))));
      builder.CreateCondBr(raw_null, done, build);
      builder.SetInsertPoint(build);
      llvm::Value* mask = builder.CreateSub(align, c64(1));
      llvm::Value* aligned = builder.CreateAnd(
          builder.CreateAdd(builder.CreatePtrToInt(raw, i64),
                            builder.CreateAdd(c64(header_bytes), mask)),
          builder.CreateNot(mask));
      llvm::Value* payload = builder.CreateIntToPtr(aligned,
                                                    llvm::PointerType::getUnqual(context_));
      llvm::Value* header = builder.CreateGEP(
          i8, payload, c64(0 - static_cast<std::uint64_t>(header_bytes)));
      builder.CreateStore(raw, header);
      if (debug_allocator_) {
        builder.CreateStore(size, builder.CreateGEP(i8, header, c64(8)));
        builder.CreateStore(align, builder.CreateGEP(i8, header, c64(16)));
        builder.CreateStore(llvm::ConstantInt::get(i64, kDebugMagic),
                            builder.CreateGEP(i8, header, c64(24)));
        builder.CreateCall(memset_, {builder.CreateGEP(i8, payload, c64(-16)),
                                     llvm::ConstantInt::get(
                                         llvm::Type::getInt32Ty(context_), kRedzoneByte),
                                     c64(kDebugLead)});
        builder.CreateCall(memset_, {builder.CreateGEP(i8, payload, size),
                                     llvm::ConstantInt::get(
                                         llvm::Type::getInt32Ty(context_), kRedzoneByte),
                                     c64(kDebugTrail)});
      }
      if (zero_payload) {
        // calloc semantics: language `new` allocations start zeroed.
        builder.CreateCall(memset_, {payload, llvm::ConstantInt::get(
                                                llvm::Type::getInt32Ty(context_), 0), size});
      }
      llvm::BasicBlock* finish = done;
      llvm::BasicBlock* returning = build;
      if (debug_allocator_) {
        builder.CreateAtomicRMW(llvm::AtomicRMWInst::Add, live_bytes, size,
                                llvm::MaybeAlign(8), llvm::AtomicOrdering::Monotonic);
        builder.CreateAtomicRMW(llvm::AtomicRMWInst::Add, live_count, c64(1),
                                llvm::MaybeAlign(8), llvm::AtomicOrdering::Monotonic);
        llvm::Value* was_registered = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Xchg, atexit_registered,
            llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1),
            llvm::MaybeAlign(1), llvm::AtomicOrdering::Monotonic);
        llvm::BasicBlock* register_block =
            llvm::BasicBlock::Create(context_, "register", alloc);
        finish = llvm::BasicBlock::Create(context_, "finish", alloc);
        returning = finish;
        builder.CreateCondBr(
            builder.CreateICmpEQ(was_registered,
                                 llvm::ConstantInt::get(
                                     llvm::Type::getInt8Ty(context_), 0)),
            register_block, finish);
        builder.SetInsertPoint(register_block);
        builder.CreateCall(atexit_fn, {leak_report});
        builder.CreateBr(finish);
        builder.SetInsertPoint(finish);
      }
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      llvm::PHINode* result = builder.CreatePHI(
          llvm::PointerType::getUnqual(context_), 3);
      llvm::Value* null_pointer = llvm::ConstantPointerNull::get(
          llvm::cast<llvm::PointerType>(llvm::PointerType::getUnqual(context_)));
      result->addIncoming(null_pointer, overflow);
      result->addIncoming(null_pointer, alloc_block);
      result->addIncoming(payload, returning);
      builder.CreateRet(result);
      return alloc;
    };
    alloc_hook_ = build_alloc("muc_rt_alloc", true);
    (void)build_alloc("muc_rt_alloc_uninit", false);

    free_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                {llvm::PointerType::getUnqual(context_)}, false),
        llvm::Function::ExternalLinkage, "muc_rt_free", *module_);
    {
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
      const auto c64 = [&](std::uint64_t value) {
        return llvm::ConstantInt::get(i64, value);
      };
      llvm::BasicBlock* entry = llvm::BasicBlock::Create(context_, "entry", free_hook_);
      llvm::BasicBlock* body = llvm::BasicBlock::Create(context_, "body", free_hook_);
      llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", free_hook_);
      llvm::IRBuilder<> builder(entry);
      llvm::Value* pointer = free_hook_->getArg(0);
      builder.CreateCondBr(
          builder.CreateICmpEQ(pointer,
                               llvm::ConstantPointerNull::get(
                                   llvm::cast<llvm::PointerType>(
                                       llvm::PointerType::getUnqual(context_)))),
          done, body);
      builder.SetInsertPoint(body);
      llvm::Value* header = builder.CreateGEP(
          i8, pointer, c64(0 - static_cast<std::uint64_t>(header_bytes)));
      if (debug_allocator_) {
        llvm::BasicBlock* check_magic =
            llvm::BasicBlock::Create(context_, "check.magic", free_hook_);
        llvm::BasicBlock* check_lead =
            llvm::BasicBlock::Create(context_, "check.lead", free_hook_);
        llvm::BasicBlock* check_trail =
            llvm::BasicBlock::Create(context_, "check.trail", free_hook_);
        llvm::BasicBlock* release =
            llvm::BasicBlock::Create(context_, "release", free_hook_);
        llvm::BasicBlock* free_now =
            llvm::BasicBlock::Create(context_, "free.now", free_hook_);
        llvm::BasicBlock* quarantine =
            llvm::BasicBlock::Create(context_, "quarantine", free_hook_);
        llvm::BasicBlock* evict =
            llvm::BasicBlock::Create(context_, "evict", free_hook_);
        llvm::BasicBlock* corrupt =
            llvm::BasicBlock::Create(context_, "corrupt", free_hook_);
        llvm::BasicBlock* double_free =
            llvm::BasicBlock::Create(context_, "double.free", free_hook_);
        llvm::Value* magic =
            builder.CreateLoad(i64, builder.CreateGEP(i8, header, c64(24)), "magic");
        // Freeing clears the magic, so a zeroed magic means this payload was already freed
        // (the quarantine keeps the header intact long enough to tell).
        builder.CreateCondBr(builder.CreateICmpEQ(magic, c64(0)), double_free, check_magic);
        builder.SetInsertPoint(check_magic);
        builder.CreateCondBr(builder.CreateICmpNE(
                                 magic, llvm::ConstantInt::get(i64, kDebugMagic)),
                             corrupt, check_lead);
        builder.SetInsertPoint(check_lead);
        llvm::Value* lead = builder.CreateCall(
            memcmp_, {builder.CreateGEP(i8, pointer, c64(-16)),
                      llvm::ConstantExpr::getBitCast(redzone_,
                                                     llvm::PointerType::getUnqual(context_)),
                      c64(kDebugLead)});
        builder.CreateCondBr(builder.CreateICmpNE(lead, llvm::ConstantInt::get(
                                                             llvm::Type::getInt32Ty(context_),
                                                             0)),
                             corrupt, check_trail);
        builder.SetInsertPoint(check_trail);
        llvm::Value* size = builder.CreateLoad(i64, builder.CreateGEP(i8, header, c64(8)));
        llvm::Value* trail = builder.CreateCall(
            memcmp_, {builder.CreateGEP(i8, pointer, size),
                      llvm::ConstantExpr::getBitCast(redzone_,
                                                     llvm::PointerType::getUnqual(context_)),
                      c64(kDebugTrail)});
        builder.CreateCondBr(builder.CreateICmpNE(trail, llvm::ConstantInt::get(
                                                               llvm::Type::getInt32Ty(context_),
                                                               0)),
                             corrupt, release);
        builder.SetInsertPoint(release);
        builder.CreateCall(memset_, {pointer, llvm::ConstantInt::get(
                                                  llvm::Type::getInt32Ty(context_),
                                                  kPoisonByte),
                                     size});
        builder.CreateAtomicRMW(llvm::AtomicRMWInst::Sub, live_bytes, size,
                                llvm::MaybeAlign(8), llvm::AtomicOrdering::Monotonic);
        builder.CreateAtomicRMW(llvm::AtomicRMWInst::Sub, live_count, c64(1),
                                llvm::MaybeAlign(8), llvm::AtomicOrdering::Monotonic);
        builder.CreateStore(c64(0), builder.CreateGEP(i8, header, c64(24)));
        builder.CreateCondBr(
            builder.CreateICmpUGT(size, c64(kQuarantineMaxPayload)), free_now, quarantine);
        builder.SetInsertPoint(free_now);
        builder.CreateCall(free_, {builder.CreateLoad(
                                       llvm::PointerType::getUnqual(context_), header)});
        builder.CreateBr(done);
        builder.SetInsertPoint(quarantine);
        // Ring insertion is atomic so debug programs that allocate on several threads do not
        // race: the index picks a slot and the exchange claims whatever header was there.
        llvm::Value* index = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Add, quarantine_index_, c64(1),
            llvm::MaybeAlign(8), llvm::AtomicOrdering::Monotonic);
        llvm::Value* slot = builder.CreateGEP(
            llvm::ArrayType::get(llvm::PointerType::getUnqual(context_),
                                 kQuarantineSlots),
            quarantine_ring_, {c64(0), builder.CreateAnd(index, c64(kQuarantineMask))});
        llvm::Value* evicted = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Xchg, slot, header, llvm::MaybeAlign(8),
            llvm::AtomicOrdering::Monotonic);
        builder.CreateCondBr(
            builder.CreateICmpEQ(evicted,
                                 llvm::ConstantPointerNull::get(
                                     llvm::cast<llvm::PointerType>(
                                         llvm::PointerType::getUnqual(context_)))),
            done, evict);
        builder.SetInsertPoint(evict);
        builder.CreateCall(free_, {builder.CreateLoad(
                                       llvm::PointerType::getUnqual(context_), evicted)});
        builder.CreateBr(done);
        builder.SetInsertPoint(corrupt);
        builder.CreateCall(printf_,
                           {string_literal("muc: debug allocator: heap corruption detected\n")});
        builder.CreateCall(fflush_,
                           {llvm::ConstantPointerNull::get(
                               llvm::PointerType::getUnqual(context_))});
        builder.CreateCall(abort_);
        builder.CreateUnreachable();
        builder.SetInsertPoint(double_free);
        builder.CreateCall(printf_,
                           {string_literal("muc: debug allocator: double free detected\n")});
        builder.CreateCall(fflush_,
                           {llvm::ConstantPointerNull::get(
                               llvm::PointerType::getUnqual(context_))});
        builder.CreateCall(abort_);
        builder.CreateUnreachable();
      } else {
        builder.CreateCall(free_, {builder.CreateLoad(
                                       llvm::PointerType::getUnqual(context_), header)});
        builder.CreateBr(done);
      }
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    retain_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false),
        llvm::Function::ExternalLinkage, "muc_rt_retain", *module_);
    {
      llvm::BasicBlock* entry = llvm::BasicBlock::Create(context_, "entry", retain_hook_);
      llvm::BasicBlock* body = llvm::BasicBlock::Create(context_, "body", retain_hook_);
      llvm::BasicBlock* grow = llvm::BasicBlock::Create(context_, "grow", retain_hook_);
      llvm::BasicBlock* overflow =
          llvm::BasicBlock::Create(context_, "overflow", retain_hook_);
      llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", retain_hook_);
      llvm::IRBuilder<> builder(entry);
      llvm::Value* null =
          builder.CreateICmpEQ(retain_hook_->getArg(0),
                               llvm::ConstantPointerNull::get(
                                   llvm::PointerType::getUnqual(context_)));
      builder.CreateCondBr(null, done, body);
      builder.SetInsertPoint(body);
      llvm::BasicBlock* mutable_body =
          llvm::BasicBlock::Create(context_, "retain.body", retain_hook_);
      builder.CreateCondBr(is_static_object(builder, retain_hook_->getArg(0)), done,
                           mutable_body);
      builder.SetInsertPoint(mutable_body);
      const auto [strong, weak] = load_rc_counts(builder, retain_hook_->getArg(0));
      builder.CreateCondBr(
          builder.CreateICmpEQ(strong, llvm::ConstantInt::get(
                                           llvm::Type::getInt32Ty(context_), 0xFFFFFFFFu)),
          overflow, grow);
      builder.SetInsertPoint(grow);
      llvm::Value* next = builder.CreateAdd(
          strong, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1));
      builder.CreateStore(pack_rc_counts(builder, next, weak), retain_hook_->getArg(0));
      builder.CreateBr(done);
      builder.SetInsertPoint(overflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    retain_shared_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false),
        llvm::Function::ExternalLinkage, "muc_rt_retain_shared", *module_);
    {
      llvm::BasicBlock* entry =
          llvm::BasicBlock::Create(context_, "entry", retain_shared_hook_);
      llvm::BasicBlock* body =
          llvm::BasicBlock::Create(context_, "body", retain_shared_hook_);
      llvm::BasicBlock* overflow =
          llvm::BasicBlock::Create(context_, "overflow", retain_shared_hook_);
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", retain_shared_hook_);
      llvm::IRBuilder<> builder(entry);
      builder.CreateCondBr(
          builder.CreateICmpEQ(retain_shared_hook_->getArg(0),
                               llvm::ConstantPointerNull::get(
                                   llvm::cast<llvm::PointerType>(ptr))),
          done, body);
      builder.SetInsertPoint(body);
      llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
      llvm::Value* previous = nullptr;
      if (atomic_counts_) {
        previous = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Add, retain_shared_hook_->getArg(0),
            llvm::ConstantInt::get(i32, 1), llvm::MaybeAlign(4),
            llvm::AtomicOrdering::Monotonic);
      } else {
        previous = builder.CreateLoad(i32, retain_shared_hook_->getArg(0));
        builder.CreateStore(builder.CreateAdd(previous, llvm::ConstantInt::get(i32, 1)),
                            retain_shared_hook_->getArg(0));
      }
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              previous,
              llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0xFFFFFFFFu)),
          overflow, done);
      builder.SetInsertPoint(overflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    release_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false),
        llvm::Function::ExternalLinkage, "muc_rt_release", *module_);
    {
      llvm::BasicBlock* entry = llvm::BasicBlock::Create(context_, "entry", release_hook_);
      llvm::BasicBlock* body = llvm::BasicBlock::Create(context_, "body", release_hook_);
      llvm::BasicBlock* decrement = llvm::BasicBlock::Create(context_, "decrement", release_hook_);
      llvm::BasicBlock* underflow =
          llvm::BasicBlock::Create(context_, "underflow", release_hook_);
      llvm::BasicBlock* check_weak =
          llvm::BasicBlock::Create(context_, "check.weak", release_hook_);
      llvm::BasicBlock* free_block =
          llvm::BasicBlock::Create(context_, "free", release_hook_);
      llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", release_hook_);
      llvm::IRBuilder<> builder(entry);
      llvm::Value* pointer = release_hook_->getArg(0);
      llvm::Value* null = builder.CreateICmpEQ(
          pointer, llvm::ConstantPointerNull::get(
                       llvm::PointerType::getUnqual(context_)));
      builder.CreateCondBr(null, done, body);
      builder.SetInsertPoint(body);
      llvm::BasicBlock* mutable_body =
          llvm::BasicBlock::Create(context_, "release.body", release_hook_);
      builder.CreateCondBr(is_static_object(builder, pointer), done, mutable_body);
      builder.SetInsertPoint(mutable_body);
      const auto [strong, weak] = load_rc_counts(builder, pointer);
      builder.CreateCondBr(
          builder.CreateICmpEQ(strong, llvm::ConstantInt::get(
                                           llvm::Type::getInt32Ty(context_), 0)),
          underflow, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* next = builder.CreateSub(
          strong, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1));
      builder.CreateStore(pack_rc_counts(builder, next, weak), pointer);
      builder.CreateCondBr(
          builder.CreateICmpEQ(next, llvm::ConstantInt::get(
                                         llvm::Type::getInt32Ty(context_), 0)),
          check_weak, done);
      builder.SetInsertPoint(check_weak);
      builder.CreateCondBr(
          builder.CreateICmpEQ(weak, llvm::ConstantInt::get(
                                         llvm::Type::getInt32Ty(context_), 0)),
          free_block, done);
      builder.SetInsertPoint(underflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(free_block);
      builder.CreateCall(free_hook_, {pointer});
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
    weak_retain_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false),
        llvm::Function::ExternalLinkage, "muc_rt_weak_retain", *module_);
    {
      llvm::BasicBlock* entry =
          llvm::BasicBlock::Create(context_, "entry", weak_retain_hook_);
      llvm::BasicBlock* body = llvm::BasicBlock::Create(context_, "body", weak_retain_hook_);
      llvm::BasicBlock* grow = llvm::BasicBlock::Create(context_, "grow", weak_retain_hook_);
      llvm::BasicBlock* overflow =
          llvm::BasicBlock::Create(context_, "overflow", weak_retain_hook_);
      llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", weak_retain_hook_);
      llvm::IRBuilder<> builder(entry);
      builder.CreateCondBr(
          builder.CreateICmpEQ(weak_retain_hook_->getArg(0),
                               llvm::ConstantPointerNull::get(
                                   llvm::cast<llvm::PointerType>(ptr))),
          done, body);
      builder.SetInsertPoint(body);
      const auto [strong, weak] = load_rc_counts(builder, weak_retain_hook_->getArg(0));
      builder.CreateCondBr(
          builder.CreateICmpEQ(weak, llvm::ConstantInt::get(i32, 0xFFFFFFFFu)), overflow,
          grow);
      builder.SetInsertPoint(grow);
      llvm::Value* next = builder.CreateAdd(weak, llvm::ConstantInt::get(i32, 1));
      builder.CreateStore(pack_rc_counts(builder, strong, next),
                          weak_retain_hook_->getArg(0));
      builder.CreateBr(done);
      builder.SetInsertPoint(overflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    weak_release_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false),
        llvm::Function::ExternalLinkage, "muc_rt_weak_release", *module_);
    {
      llvm::BasicBlock* entry =
          llvm::BasicBlock::Create(context_, "entry", weak_release_hook_);
      llvm::BasicBlock* body =
          llvm::BasicBlock::Create(context_, "body", weak_release_hook_);
      llvm::BasicBlock* decrement =
          llvm::BasicBlock::Create(context_, "decrement", weak_release_hook_);
      llvm::BasicBlock* underflow =
          llvm::BasicBlock::Create(context_, "underflow", weak_release_hook_);
      llvm::BasicBlock* check_strong =
          llvm::BasicBlock::Create(context_, "check.strong", weak_release_hook_);
      llvm::BasicBlock* free_block =
          llvm::BasicBlock::Create(context_, "free", weak_release_hook_);
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", weak_release_hook_);
      llvm::IRBuilder<> builder(entry);
      llvm::Value* pointer = weak_release_hook_->getArg(0);
      builder.CreateCondBr(
          builder.CreateICmpEQ(pointer,
                               llvm::ConstantPointerNull::get(
                                   llvm::cast<llvm::PointerType>(ptr))),
          done, body);
      builder.SetInsertPoint(body);
      const auto [strong, weak] = load_rc_counts(builder, pointer);
      builder.CreateCondBr(
          builder.CreateICmpEQ(weak, llvm::ConstantInt::get(i32, 0)),
          underflow, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* next = builder.CreateSub(weak, llvm::ConstantInt::get(i32, 1));
      builder.CreateStore(pack_rc_counts(builder, strong, next), pointer);
      builder.CreateCondBr(
          builder.CreateICmpEQ(next, llvm::ConstantInt::get(i32, 0)),
          check_strong, done);
      builder.SetInsertPoint(check_strong);
      builder.CreateCondBr(
          builder.CreateICmpEQ(strong, llvm::ConstantInt::get(i32, 0)),
          free_block, done);
      builder.SetInsertPoint(underflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(free_block);
      builder.CreateCall(free_hook_, {pointer});
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    weak_upgrade_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(ptr, {ptr}, false), llvm::Function::ExternalLinkage,
        "muc_rt_weak_upgrade", *module_);
    {
      llvm::BasicBlock* entry =
          llvm::BasicBlock::Create(context_, "entry", weak_upgrade_hook_);
      llvm::BasicBlock* body =
          llvm::BasicBlock::Create(context_, "body", weak_upgrade_hook_);
      llvm::BasicBlock* grow =
          llvm::BasicBlock::Create(context_, "grow", weak_upgrade_hook_);
      llvm::BasicBlock* check =
          llvm::BasicBlock::Create(context_, "check", weak_upgrade_hook_);
      llvm::BasicBlock* overflow =
          llvm::BasicBlock::Create(context_, "overflow", weak_upgrade_hook_);
      llvm::BasicBlock* null_block =
          llvm::BasicBlock::Create(context_, "null", weak_upgrade_hook_);
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", weak_upgrade_hook_);
      llvm::IRBuilder<> builder(entry);
      builder.CreateCondBr(
          builder.CreateICmpEQ(weak_upgrade_hook_->getArg(0),
                               llvm::ConstantPointerNull::get(
                                   llvm::cast<llvm::PointerType>(ptr))),
          null_block, body);
      builder.SetInsertPoint(body);
      const auto [strong, weak] = load_rc_counts(builder, weak_upgrade_hook_->getArg(0));
      builder.CreateCondBr(
          builder.CreateICmpEQ(strong, llvm::ConstantInt::get(i32, 0)), null_block,
          check);
      builder.SetInsertPoint(check);
      builder.CreateCondBr(
          builder.CreateICmpEQ(strong, llvm::ConstantInt::get(i32, 0xFFFFFFFFu)),
          overflow, grow);
      builder.SetInsertPoint(overflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(grow);
      llvm::Value* next = builder.CreateAdd(strong, llvm::ConstantInt::get(i32, 1));
      builder.CreateStore(pack_rc_counts(builder, next, weak),
                          weak_upgrade_hook_->getArg(0));
      builder.CreateRet(weak_upgrade_hook_->getArg(0));
      builder.SetInsertPoint(null_block);
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRet(
          llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr)));
    }

    exc_value_ = new llvm::GlobalVariable(
        *module_, ptr, false, llvm::GlobalValue::InternalLinkage,
        llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr)),
        "muc_exc_value");
    exc_tag_ = new llvm::GlobalVariable(*module_, i64, false,
                                        llvm::GlobalValue::InternalLinkage,
                                        llvm::ConstantInt::get(i64, 0), "muc_exc_tag");
    exc_pending_ = new llvm::GlobalVariable(
        *module_, llvm::Type::getInt8Ty(context_), false,
        llvm::GlobalValue::InternalLinkage,
        llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0), "muc_exc_pending");
    exc_message_ = new llvm::GlobalVariable(
        *module_, ptr, false, llvm::GlobalValue::InternalLinkage,
        llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr)),
        "muc_exc_message");
    exc_message_len_ = new llvm::GlobalVariable(
        *module_, i64, false, llvm::GlobalValue::InternalLinkage,
        llvm::ConstantInt::get(i64, 0), "muc_exc_message_len");
    // Pending-mode exception state is per execution thread: concurrent carrier tasks
    // throwing/catching on different OS threads must not clobber each other's pending
    // flag, tag, payload or message.
    for (llvm::GlobalVariable* state :
         {exc_value_, exc_tag_, exc_pending_, exc_message_, exc_message_len_}) {
      state->setThreadLocalMode(llvm::GlobalValue::GeneralDynamicTLSModel);
    }

    copy_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                {llvm::PointerType::getUnqual(context_),
                                 llvm::PointerType::getUnqual(context_),
                                 llvm::Type::getInt64Ty(context_)},
                                false),
        llvm::Function::ExternalLinkage, "muc_rt_copy", *module_);
    {
      llvm::BasicBlock* entry = llvm::BasicBlock::Create(context_, "entry", copy_hook_);
      llvm::BasicBlock* cond = llvm::BasicBlock::Create(context_, "cond", copy_hook_);
      llvm::BasicBlock* body = llvm::BasicBlock::Create(context_, "body", copy_hook_);
      llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", copy_hook_);
      llvm::IRBuilder<> builder(entry);
      builder.CreateBr(cond);
      builder.SetInsertPoint(cond);
      llvm::PHINode* index = builder.CreatePHI(llvm::Type::getInt64Ty(context_), 2);
      index->addIncoming(llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
                         entry);
      builder.CreateCondBr(
          builder.CreateICmpUGE(index, copy_hook_->getArg(2)), done, body);
      builder.SetInsertPoint(body);
      llvm::Value* byte = builder.CreateLoad(
          llvm::Type::getInt8Ty(context_),
          builder.CreateGEP(llvm::Type::getInt8Ty(context_), copy_hook_->getArg(1),
                            index));
      builder.CreateStore(
          byte, builder.CreateGEP(llvm::Type::getInt8Ty(context_),
                                  copy_hook_->getArg(0), index));
      llvm::Value* next = builder.CreateAdd(
          index, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));
      index->addIncoming(next, body);
      builder.CreateBr(cond);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    // Dynamic arrays always use non-atomic RC (decision 138 / S13.4.R01.6); only shared
    // classes (including String's owner buffer) use the atomic paths.
    const auto array_rc_add = [&](llvm::IRBuilder<>& builder, llvm::Value* address,
                                  llvm::Value* delta) {
      llvm::Type* i64 = builder.getInt64Ty();
      llvm::Value* previous =
          builder.CreateAlignedLoad(i64, address, llvm::MaybeAlign(8));
      builder.CreateAlignedStore(builder.CreateAdd(previous, delta), address,
                                 llvm::MaybeAlign(8));
      return previous;
    };

    array_retain_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr}, false),
        llvm::GlobalValue::ExternalLinkage, "muc_rt_array_retain", *module_);
    {
      llvm::IRBuilder<> builder(
          llvm::BasicBlock::Create(context_, "entry", array_retain_hook_));
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", array_retain_hook_);
      llvm::BasicBlock* increment =
          llvm::BasicBlock::Create(context_, "inc", array_retain_hook_);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              array_retain_hook_->getArg(0),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          done, increment);
      builder.SetInsertPoint(increment);
      array_rc_add(builder, array_retain_hook_->getArg(0),
                   llvm::ConstantInt::get(i64, 1));
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    array_release_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                {ptr, i64, ptr, i64}, false),
        llvm::GlobalValue::ExternalLinkage, "muc_rt_array_release", *module_);
    {
      llvm::IRBuilder<> builder(
          llvm::BasicBlock::Create(context_, "entry", array_release_hook_));
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", array_release_hook_);
      llvm::BasicBlock* decrement =
          llvm::BasicBlock::Create(context_, "dec", array_release_hook_);
      llvm::BasicBlock* drop_check =
          llvm::BasicBlock::Create(context_, "drop.check", array_release_hook_);
      llvm::BasicBlock* loop_entry =
          llvm::BasicBlock::Create(context_, "drop.entry", array_release_hook_);
      llvm::BasicBlock* loop_cond =
          llvm::BasicBlock::Create(context_, "drop.cond", array_release_hook_);
      llvm::BasicBlock* loop_body =
          llvm::BasicBlock::Create(context_, "drop.body", array_release_hook_);
      llvm::BasicBlock* call_drop =
          llvm::BasicBlock::Create(context_, "drop.call", array_release_hook_);
      llvm::BasicBlock* loop_next =
          llvm::BasicBlock::Create(context_, "drop.next", array_release_hook_);
      llvm::BasicBlock* release =
          llvm::BasicBlock::Create(context_, "free", array_release_hook_);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              array_release_hook_->getArg(0),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          done, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* previous = array_rc_add(builder, array_release_hook_->getArg(0),
                                           llvm::ConstantInt::getSigned(i64, -1));
      llvm::Value* next = builder.CreateSub(previous, llvm::ConstantInt::get(i64, 1));
      builder.CreateCondBr(
          builder.CreateICmpEQ(next, llvm::ConstantInt::get(i64, 0)), drop_check,
          done);
      builder.SetInsertPoint(drop_check);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              array_release_hook_->getArg(2),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          release, loop_entry);
      builder.SetInsertPoint(loop_entry);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(loop_cond);
      llvm::PHINode* index = builder.CreatePHI(i64, 2);
      index->addIncoming(llvm::ConstantInt::get(i64, 0), loop_entry);
      llvm::Value* length = builder.CreateLoad(
          i64, builder.CreateGEP(llvm::Type::getInt8Ty(context_),
                                 array_release_hook_->getArg(0),
                                 llvm::ConstantInt::get(i64, 8)));
      builder.CreateCondBr(builder.CreateICmpUGE(index, length), release, loop_body);
      builder.SetInsertPoint(loop_body);
      llvm::Value* element_address = builder.CreateGEP(
          llvm::Type::getInt8Ty(context_), array_release_hook_->getArg(0),
          builder.CreateAdd(array_release_hook_->getArg(3),
                            builder.CreateMul(index, array_release_hook_->getArg(1))));
      llvm::Value* element =
          builder.CreateLoad(llvm::PointerType::getUnqual(context_), element_address);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              element,
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          loop_next, call_drop);
      builder.SetInsertPoint(call_drop);
      builder.CreateCall(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                  {llvm::PointerType::getUnqual(context_)}, false),
          array_release_hook_->getArg(2), {element});
      builder.CreateBr(loop_next);
      builder.SetInsertPoint(loop_next);
      llvm::Value* index_next =
          builder.CreateAdd(index, llvm::ConstantInt::get(i64, 1));
      index->addIncoming(index_next, loop_next);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(release);
      builder.CreateCall(free_hook_, {array_release_hook_->getArg(0)});
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }


    array_release_interface_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr, i64, ptr, i64},
                                false),
        llvm::GlobalValue::ExternalLinkage, "muc_rt_array_release_interface", *module_);
    {
      llvm::IRBuilder<> builder(llvm::BasicBlock::Create(
          context_, "entry", array_release_interface_hook_));
      llvm::BasicBlock* done = llvm::BasicBlock::Create(
          context_, "done", array_release_interface_hook_);
      llvm::BasicBlock* decrement = llvm::BasicBlock::Create(
          context_, "dec", array_release_interface_hook_);
      llvm::BasicBlock* loop_entry = llvm::BasicBlock::Create(
          context_, "drop.entry", array_release_interface_hook_);
      llvm::BasicBlock* loop_cond = llvm::BasicBlock::Create(
          context_, "drop.cond", array_release_interface_hook_);
      llvm::BasicBlock* loop_body = llvm::BasicBlock::Create(
          context_, "drop.body", array_release_interface_hook_);
      llvm::BasicBlock* call_drop = llvm::BasicBlock::Create(
          context_, "drop.call", array_release_interface_hook_);
      llvm::BasicBlock* loop_next = llvm::BasicBlock::Create(
          context_, "drop.next", array_release_interface_hook_);
      llvm::BasicBlock* release = llvm::BasicBlock::Create(
          context_, "free", array_release_interface_hook_);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              array_release_interface_hook_->getArg(0),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          done, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* previous = array_rc_add(
          builder, array_release_interface_hook_->getArg(0),
          llvm::ConstantInt::getSigned(i64, -1));
      llvm::Value* next = builder.CreateSub(previous, llvm::ConstantInt::get(i64, 1));
      builder.CreateCondBr(
          builder.CreateICmpEQ(next, llvm::ConstantInt::get(i64, 0)), loop_entry, done);
      builder.SetInsertPoint(loop_entry);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(loop_cond);
      llvm::PHINode* index = builder.CreatePHI(i64, 2);
      index->addIncoming(llvm::ConstantInt::get(i64, 0), loop_entry);
      llvm::Value* length = builder.CreateLoad(
          i64, builder.CreateGEP(llvm::Type::getInt8Ty(context_),
                                 array_release_interface_hook_->getArg(0),
                                 llvm::ConstantInt::get(i64, 8)));
      builder.CreateCondBr(builder.CreateICmpUGE(index, length), release, loop_body);
      builder.SetInsertPoint(loop_body);
      llvm::Value* element_address = builder.CreateGEP(
          llvm::Type::getInt8Ty(context_), array_release_interface_hook_->getArg(0),
          builder.CreateAdd(array_release_interface_hook_->getArg(3),
                            builder.CreateMul(index, array_release_interface_hook_->getArg(1))));
      llvm::Value* data = builder.CreateLoad(
          llvm::PointerType::getUnqual(context_), element_address);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              data, llvm::ConstantPointerNull::get(
                        llvm::PointerType::getUnqual(context_))),
          loop_next, call_drop);
      builder.SetInsertPoint(call_drop);
      llvm::Value* itable = builder.CreateLoad(
          llvm::PointerType::getUnqual(context_),
          builder.CreateGEP(llvm::Type::getInt8Ty(context_), element_address,
                            llvm::ConstantInt::get(i64, 8)));
      // Slot 0 is the shared flag; slot 1 is the drop function (S08.3.R04).
      llvm::Value* destroy_fn = builder.CreateLoad(
          llvm::PointerType::getUnqual(context_),
          builder.CreateGEP(llvm::PointerType::getUnqual(context_), itable,
                            llvm::ConstantInt::get(i64, 1)));
      builder.CreateCall(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                  {llvm::PointerType::getUnqual(context_)}, false),
          destroy_fn, {data});
      builder.CreateBr(loop_next);
      builder.SetInsertPoint(loop_next);
      llvm::Value* index_next = builder.CreateAdd(index, llvm::ConstantInt::get(i64, 1));
      index->addIncoming(index_next, loop_next);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(release);
      builder.CreateCall(free_hook_, {array_release_interface_hook_->getArg(0)});
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    array_release_struct_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                {ptr, i64, ptr, i64}, false),
        llvm::GlobalValue::ExternalLinkage, "muc_rt_array_release_struct",
        *module_);
    {
      llvm::IRBuilder<> builder(llvm::BasicBlock::Create(
          context_, "entry", array_release_struct_hook_));
      llvm::BasicBlock* done = llvm::BasicBlock::Create(
          context_, "done", array_release_struct_hook_);
      llvm::BasicBlock* decrement = llvm::BasicBlock::Create(
          context_, "dec", array_release_struct_hook_);
      llvm::BasicBlock* loop_entry = llvm::BasicBlock::Create(
          context_, "drop.entry", array_release_struct_hook_);
      llvm::BasicBlock* loop_cond = llvm::BasicBlock::Create(
          context_, "drop.cond", array_release_struct_hook_);
      llvm::BasicBlock* loop_body = llvm::BasicBlock::Create(
          context_, "drop.body", array_release_struct_hook_);
      llvm::BasicBlock* release = llvm::BasicBlock::Create(
          context_, "free", array_release_struct_hook_);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              array_release_struct_hook_->getArg(0),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          done, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* previous = array_rc_add(
          builder, array_release_struct_hook_->getArg(0),
          llvm::ConstantInt::getSigned(i64, -1));
      llvm::Value* next = builder.CreateSub(previous, llvm::ConstantInt::get(i64, 1));
      builder.CreateCondBr(
          builder.CreateICmpEQ(next, llvm::ConstantInt::get(i64, 0)), loop_entry,
          done);
      builder.SetInsertPoint(loop_entry);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(loop_cond);
      llvm::PHINode* index = builder.CreatePHI(i64, 2);
      index->addIncoming(llvm::ConstantInt::get(i64, 0), loop_entry);
      llvm::Value* length = builder.CreateLoad(
          i64, builder.CreateGEP(llvm::Type::getInt8Ty(context_),
                                 array_release_struct_hook_->getArg(0),
                                 llvm::ConstantInt::get(i64, 8)));
      builder.CreateCondBr(builder.CreateICmpUGE(index, length), release, loop_body);
      builder.SetInsertPoint(loop_body);
      llvm::Value* element_address = builder.CreateGEP(
          llvm::Type::getInt8Ty(context_), array_release_struct_hook_->getArg(0),
          builder.CreateAdd(array_release_struct_hook_->getArg(3),
                            builder.CreateMul(index, array_release_struct_hook_->getArg(1))));
      builder.CreateCall(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                  {llvm::PointerType::getUnqual(context_)}, false),
          array_release_struct_hook_->getArg(2), {element_address});
      llvm::Value* index_next =
          builder.CreateAdd(index, llvm::ConstantInt::get(i64, 1));
      index->addIncoming(index_next, loop_body);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(release);
      builder.CreateCall(free_hook_, {array_release_struct_hook_->getArg(0)});
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    // A capturing delegate's environment is shared by the spawning task and its carrier
    // workers, so both its retain and release must be atomic (unlike single-task arrays).
    env_retain_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr}, false),
        llvm::GlobalValue::ExternalLinkage, "muc_rt_env_retain", *module_);
    {
      llvm::IRBuilder<> builder(
          llvm::BasicBlock::Create(context_, "entry", env_retain_hook_));
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", env_retain_hook_);
      llvm::BasicBlock* increment =
          llvm::BasicBlock::Create(context_, "inc", env_retain_hook_);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              env_retain_hook_->getArg(0),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          done, increment);
      builder.SetInsertPoint(increment);
      if (atomic_counts_) {
        builder.CreateAtomicRMW(llvm::AtomicRMWInst::Add, env_retain_hook_->getArg(0),
                                llvm::ConstantInt::get(i64, 1), llvm::MaybeAlign(8),
                                llvm::AtomicOrdering::Monotonic);
      } else {
        llvm::Value* current = builder.CreateLoad(i64, env_retain_hook_->getArg(0));
        builder.CreateStore(builder.CreateAdd(current, llvm::ConstantInt::get(i64, 1)),
                            env_retain_hook_->getArg(0));
      }
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }
    env_release_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr}, false),
        llvm::GlobalValue::ExternalLinkage, "muc_rt_env_release", *module_);
    {
      llvm::IRBuilder<> builder(
          llvm::BasicBlock::Create(context_, "entry", env_release_hook_));
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "done", env_release_hook_);
      llvm::BasicBlock* decrement =
          llvm::BasicBlock::Create(context_, "dec", env_release_hook_);
      llvm::BasicBlock* free_block =
          llvm::BasicBlock::Create(context_, "free", env_release_hook_);
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              env_release_hook_->getArg(0),
              llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_))),
          done, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* rc = nullptr;
      if (atomic_counts_) {
        rc = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Sub, env_release_hook_->getArg(0),
            llvm::ConstantInt::get(i64, 1), llvm::MaybeAlign(8),
            llvm::AtomicOrdering::AcquireRelease);
      } else {
        rc = builder.CreateLoad(i64, env_release_hook_->getArg(0));
        builder.CreateStore(builder.CreateSub(rc, llvm::ConstantInt::get(i64, 1)),
                            env_release_hook_->getArg(0));
      }
      llvm::Value* next = builder.CreateSub(rc, llvm::ConstantInt::get(i64, 1));
      builder.CreateCondBr(
          builder.CreateICmpEQ(next, llvm::ConstantInt::get(i64, 0)), free_block,
          done);
      builder.SetInsertPoint(free_block);
      llvm::Value* drop_fn = builder.CreateLoad(
          ptr, builder.CreateGEP(llvm::Type::getInt8Ty(context_),
                                 env_release_hook_->getArg(0),
                                 llvm::ConstantInt::get(i64, 8)));
      builder.CreateCall(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr}, false),
          drop_fn, {env_release_hook_->getArg(0)});
      builder.CreateCall(free_hook_, {env_release_hook_->getArg(0)});
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      builder.CreateRetVoid();
    }

    bounds_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {i64, i64, ptr, i32}, false),
        llvm::Function::ExternalLinkage, "muc_rt_bounds_fail", *module_);
    {
      llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context_, "entry", bounds_hook_));
      llvm::Value* format = string_literal(
          "%s:%d: bounds check failed (index %lld, length %lld)\n");
      std::vector<llvm::Value*> args{format, bounds_hook_->getArg(2), bounds_hook_->getArg(3),
                                     bounds_hook_->getArg(0), bounds_hook_->getArg(1)};
      builder.CreateCall(printf_, args);
      builder.CreateCall(fflush_,
                         {llvm::ConstantPointerNull::get(
                             llvm::PointerType::getUnqual(context_))});
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
    }

    null_hook_ = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr, i32}, false),
        llvm::Function::ExternalLinkage, "muc_rt_null_fail", *module_);
    {
      llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context_, "entry", null_hook_));
      llvm::Value* format = string_literal("%s:%d: null pointer dereference\n");
      std::vector<llvm::Value*> args{format, null_hook_->getArg(0), null_hook_->getArg(1)};
      builder.CreateCall(printf_, args);
      builder.CreateCall(fflush_,
                         {llvm::ConstantPointerNull::get(
                             llvm::PointerType::getUnqual(context_))});
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
    }

    // Library reference-count overflow (std.rc) must abort in every build mode, including
    // --eh=none/--release without a linked runtime object, so emit the hook into the
    // module alongside the other generated runtime helpers.
    llvm::Function* rc_overflow_hook = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {}, false),
        llvm::Function::ExternalLinkage, "muc_rt_rc_overflow", *module_);
    {
      llvm::IRBuilder<> builder(
          llvm::BasicBlock::Create(context_, "entry", rc_overflow_hook));
      builder.CreateCall(printf_, {string_literal("muc: reference count overflow\n")});
      builder.CreateCall(fflush_,
                         {llvm::ConstantPointerNull::get(
                             llvm::PointerType::getUnqual(context_))});
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
    }
  }

  void Generator::emit_task_join_status_check(llvm::IRBuilder<>& builder,
                                              llvm::Value* status) {
    llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
    llvm::BasicBlock* failed =
        llvm::BasicBlock::Create(context_, "join.fail", current_llvm_function_);
    llvm::BasicBlock* ok =
        llvm::BasicBlock::Create(context_, "join.ok", current_llvm_function_);
    builder.CreateCondBr(
        builder.CreateICmpNE(status, llvm::ConstantInt::get(i32, 0)), failed, ok);
    builder.SetInsertPoint(failed);
    llvm::Value* format = string_literal("muc: task join failed (status %d)\n");
    builder.CreateCall(printf_, {format, status});
    builder.CreateCall(fflush_,
                       {llvm::ConstantPointerNull::get(
                           llvm::PointerType::getUnqual(context_))});
    builder.CreateCall(abort_);
    builder.CreateUnreachable();
    builder.SetInsertPoint(ok);
  }


  llvm::Value* Generator::emit_alloc(llvm::IRBuilder<>& builder, llvm::Value* bytes,
                                     std::uint64_t align) {
    assert(align != 0 && (align & (align - 1)) == 0 && "alignment must be a power of two");
    return builder.CreateCall(
        alloc_hook_,
        {bytes, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), align)});
  }


  void Generator::emit_free(llvm::IRBuilder<>& builder, llvm::Value* pointer) {
    builder.CreateCall(free_hook_, {pointer});
  }


  void Generator::branch_on_failure(llvm::IRBuilder<>& builder, llvm::Value* condition,
                         BlockId fail_block) {
    llvm::BasicBlock* ok =
        llvm::BasicBlock::Create(context_, "check.ok", current_llvm_function_);
    builder.CreateCondBr(condition, current_blocks_->at(fail_block.value()), ok);
    builder.SetInsertPoint(ok);
  }


  void Generator::emit_guard(llvm::IRBuilder<>& builder, llvm::Value* condition, llvm::Function* hook,
                  const std::vector<llvm::Value*>& args) {
    llvm::BasicBlock* ok =
        llvm::BasicBlock::Create(context_, "check.ok", current_llvm_function_);
    llvm::BasicBlock* fail_block =
        llvm::BasicBlock::Create(context_, "check.fail", current_llvm_function_);
    builder.CreateCondBr(condition, fail_block, ok);
    builder.SetInsertPoint(fail_block);
    builder.CreateCall(hook, args);
    builder.CreateUnreachable();
    builder.SetInsertPoint(ok);
  }


  llvm::Function* Generator::env_drop(TypeId env_type) {
    if (const auto found = env_drops_.find(env_type.value());
        found != env_drops_.end()) {
      return found->second;
    }
    llvm::Function* drop = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                {llvm::PointerType::getUnqual(context_)}, false),
        llvm::GlobalValue::InternalLinkage,
        "muc_env_drop_" + std::to_string(env_type.value()), *module_);
    llvm::IRBuilder<> builder(
        llvm::BasicBlock::Create(context_, "entry", drop));
    const TypeInfo& env = types_.info(env_type);
    for (std::size_t i = 2; i < env.fields.size(); ++i) {
      const TypeId field_type = env.fields[i].type;
      llvm::Value* address = builder.CreateStructGEP(
          type(env_type), drop->getArg(0), static_cast<unsigned>(i));
      if (env.fields[i].is_weak) {
        llvm::Value* handle = builder.CreateLoad(type(field_type), address);
        builder.CreateCall(weak_release_hook_, {handle});
      } else {
        emit_release_at(builder, field_type, address);
      }
    }
    builder.CreateRetVoid();
    env_drops_[env_type.value()] = drop;
    return drop;
  }


  llvm::Function* Generator::delegate_thunk(FuncId id) {
    if (const auto found = delegate_thunks_.find(id.value());
        found != delegate_thunks_.end()) {
      return found->second;
    }
    const mir::MirFunction& target = unit_.functions.at(id.value());
    std::vector<llvm::Type*> params{llvm::PointerType::getUnqual(context_)};
    for (MirLocalId param : target.params) {
      params.push_back(type(target.locals[param.value()].type));
    }
    llvm::Function* thunk = llvm::Function::Create(
        llvm::FunctionType::get(type(target.return_type), params, false),
        llvm::GlobalValue::InternalLinkage,
        "muc_delegate_thunk_" + std::to_string(id.value()), *module_);
    llvm::IRBuilder<> builder(
        llvm::BasicBlock::Create(context_, "entry", thunk));
    const bool c_abi = target.is_extern || target.is_export || target.is_c_abi;
    const CAggregate return_coercion =
        c_abi ? c_aggregate(target.return_type) : CAggregate::None;
    std::vector<llvm::Value*> args;
    std::vector<TypeId> arg_types;
    llvm::Value* sret_slot = nullptr;
    if (return_coercion == CAggregate::ByRef) {
      sret_slot = entry_alloca(builder, type(target.return_type),
                               types_.info(target.return_type).align);
      args.push_back(sret_slot);
    }
    for (std::size_t i = 1; i < params.size(); ++i) {
      const TypeId param_type = target.locals[target.params[i - 1].value()].type;
      arg_types.push_back(param_type);
      llvm::Value* value = thunk->getArg(static_cast<unsigned>(i));
      const CAggregate coercion =
          c_abi ? c_aggregate(param_type) : CAggregate::None;
      if (is_value_coercion(coercion)) {
        llvm::Value* temp = entry_alloca(builder, value->getType(),
                                         types_.info(param_type).align);
        builder.CreateStore(value, temp);
        value = builder.CreateLoad(
            coerce_type(param_type),
            builder.CreateBitCast(temp, llvm::PointerType::get(context_, 0)));
      } else if (coercion == CAggregate::ByRef) {
        llvm::Value* temp = entry_alloca(builder, value->getType(),
                                         types_.info(param_type).align);
        builder.CreateStore(value, temp);
        value = temp;
      }
      args.push_back(value);
    }
    llvm::CallBase* result =
        builder.CreateCall(llvm_functions_.at(id.value()), args);
    if (c_abi) {
      add_c_abi_call_attrs(result, target.return_type, arg_types, 0);
    }
    if (types_.is_void(target.return_type)) {
      builder.CreateRetVoid();
    } else if (is_value_coercion(return_coercion)) {
      llvm::Value* temp =
          entry_alloca(builder, type(target.return_type),
                       types_.info(target.return_type).align);
      builder.CreateStore(result, builder.CreateBitCast(
                                      temp, llvm::PointerType::get(context_, 0)));
      builder.CreateRet(builder.CreateLoad(type(target.return_type), temp));
    } else if (return_coercion == CAggregate::ByRef) {
      builder.CreateRet(builder.CreateLoad(type(target.return_type), sret_slot));
    } else {
      builder.CreateRet(result);
    }
    delegate_thunks_[id.value()] = thunk;
    return thunk;
  }

}  // namespace codegen_detail
}  // namespace muc
