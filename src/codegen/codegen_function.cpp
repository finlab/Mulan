// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      function declarations, bodies, slots, and place addresses
// not:       expression/statement lowering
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

namespace {

// The unwind successor of a statement that can raise (null when it has none).
const mir::UnwindEdge* statement_unwind_edge(const mir::Stmt& statement) {
  return std::visit(
      [](const auto& data) -> const mir::UnwindEdge* {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, mir::CallStmt> ||
                      std::is_same_v<T, mir::DynamicCallStmt> ||
                      std::is_same_v<T, mir::IndirectCallStmt> ||
                      std::is_same_v<T, mir::ThrowStmt> ||
                      std::is_same_v<T, mir::ThrowTransferredStmt> ||
                      std::is_same_v<T, mir::RaiseExceptionStmt>) {
          return &data.unwind;
        } else {
          return nullptr;
        }
      },
      statement.data);
}

}  // namespace

  void Generator::build_function_declaration(const mir::MirFunction& function) {
    const bool c_abi = function.is_extern || function.is_export || function.is_c_abi;
    const CAggregate return_coercion =
        c_abi ? c_aggregate(function.return_type) : CAggregate::None;
    llvm::Type* return_type =
        return_coercion == CAggregate::None
            ? type(function.return_type)
            : (is_value_coercion(return_coercion))
                  ? coerce_type(function.return_type)
                  : llvm::Type::getVoidTy(context_);
    std::vector<llvm::Type*> params;
    params.reserve(function.params.size() + 1);
    if (return_coercion == CAggregate::ByRef) {
      params.push_back(llvm::PointerType::getUnqual(context_));
    }
    for (MirLocalId param : function.params) {
      const TypeId param_type = function.locals[param.value()].type;
      const CAggregate coercion = c_abi ? c_aggregate(param_type) : CAggregate::None;
      params.push_back(coercion == CAggregate::None
                           ? type(param_type)
                           : (is_value_coercion(coercion))
                                 ? coerce_type(param_type)
                                 : llvm::PointerType::getUnqual(context_));
    }
    auto* function_type =
        llvm::FunctionType::get(return_type, params, function.is_variadic);
    // Reuse an existing declaration with the same signature (the runtime pre-declares
    // malloc/free/printf); a direct Create would uniquify the symbol (`malloc.8`) and break
    // linking of the C ABI.
    std::string_view symbol_name = function.codegen_name.valid()
                                       ? interner_.view(function.codegen_name)
                                       : interner_.view(function.name);
    std::string generated_symbol_name;
    const bool wrapped_entry =
        function.id == unit_.entry_main && !unit_.unit_init_order.empty();
    if (wrapped_entry) symbol_name = "__muc_user_main";
    if (symbol_name == "main" && function.id != unit_.entry_main) {
      // A non-entry unit may declare its own `main` (e.g. a test file imported by a
      // harness); keep it distinct from the program entry symbol.
      generated_symbol_name = "__muc_nonentry_main_" + std::to_string(function.id.value());
      symbol_name = generated_symbol_name;
    }
    llvm::Function* llvm_function = nullptr;
    if (llvm::Function* existing = module_->getFunction(symbol_name);
        existing != nullptr && existing->getFunctionType() == function_type) {
      llvm_function = existing;
    } else {
      llvm_function = llvm::Function::Create(
          function_type, llvm::GlobalValue::ExternalLinkage, symbol_name,
          *module_);
    }
    // Keep unwind tables and frame pointers available for debuggers and future EH work.
    llvm_function->addFnAttr(llvm::Attribute::UWTable);
    llvm_function->addFnAttr("frame-pointer", "all");
    if (c_abi) {
      unsigned index = 0;
      if (return_coercion == CAggregate::ByRef) {
        llvm_function->addParamAttr(
            0, llvm::Attribute::getWithStructRetType(context_,
                                                     type(function.return_type)));
        ++index;
      }
      for (MirLocalId param : function.params) {
        const TypeId param_type = function.locals[param.value()].type;
        if (c_aggregate(param_type) == CAggregate::ByRef &&
            target_.arch == Arch::X86_64) {
          // AAPCS64 passes a memory-class composite as a plain pointer to a caller
          // copy; clang does not use byval there. SysV x86_64/Windows x64 do.
          llvm_function->addParamAttr(
              index, llvm::Attribute::getWithByValType(context_, type(param_type)));
        }
        ++index;
      }
    }
    attach_debug_subprogram(function, llvm_function);
    if (function.id == unit_.entry_main) llvm_entry_main_ = llvm_function;
    llvm_functions_.push_back(llvm_function);
  }


  void Generator::build_function_body(const mir::MirFunction& function) {
    llvm::Function* llvm_function = llvm_functions_.at(function.id.value());
    // Landing pads that no live unwind edge targets are dead (MIR lowering prunes edges
    // that have no cleanup to run). They are lowered as `unreachable`, and a function with
    // no live pad at all drops its personality: the unwinder then never calls into the
    // runtime for this frame.
    std::vector<bool> live_pad(function.blocks.size(), false);
    bool any_live_pad = false;
    for (const mir::BasicBlock& block : function.blocks) {
      for (const mir::Stmt& statement : block.stmts) {
        const mir::UnwindEdge* edge = statement_unwind_edge(statement);
        if (edge != nullptr && edge->present && edge->target.valid() &&
            edge->target.value() < live_pad.size()) {
          live_pad[edge->target.value()] = true;
          any_live_pad = true;
        }
      }
    }
    std::vector<llvm::BasicBlock*> blocks;
    blocks.reserve(function.blocks.size());
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
      blocks.push_back(
          llvm::BasicBlock::Create(context_, "bb" + std::to_string(i), llvm_function));
    }

    llvm::IRBuilder<> builder(context_);
    builder.SetInsertPoint(blocks.at(function.entry.value()));
    if (unit_.unwind_exceptions && personality_ != nullptr && any_live_pad) {
      llvm_function->setPersonalityFn(personality_);
    }

    std::vector<llvm::AllocaInst*> slots(function.locals.size(), nullptr);
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      const std::string name = local.is_temp ? "t" + std::to_string(i)
                                             : std::string(interner_.view(local.name));
      slots[i] = builder.CreateAlloca(type(local.type), nullptr, name);
      const std::uint32_t align = types_.info(local.type).align;
      slots[i]->setAlignment(llvm::Align(align == 0 ? 1 : align));
    }

    const bool c_abi = function.is_extern || function.is_export || function.is_c_abi;
    const CAggregate return_coercion =
        c_abi ? c_aggregate(function.return_type) : CAggregate::None;
    current_sret_ = nullptr;
    unsigned argument_index = 0;
    if (return_coercion == CAggregate::ByRef) {
      current_sret_ = llvm_function->getArg(argument_index++);
    }
    for (MirLocalId param : function.params) {
      llvm::Argument* argument = llvm_function->getArg(argument_index++);
      const TypeId param_type = function.locals[param.value()].type;
      const CAggregate coercion = c_abi ? c_aggregate(param_type) : CAggregate::None;
      if (is_value_coercion(coercion)) {
        builder.CreateStore(argument,
                            builder.CreateBitCast(
                                slots.at(param.value()),
                                llvm::PointerType::get(context_, 0)));
      } else if (coercion == CAggregate::ByRef) {
        const std::uint64_t bytes = (types_.info(param_type).bits + 7) / 8;
        const llvm::Align align(types_.info(param_type).align == 0
                                    ? 1
                                    : types_.info(param_type).align);
        builder.CreateMemCpy(slots.at(param.value()), align, argument, align, bytes);
      } else {
        builder.CreateStore(argument, slots.at(param.value()));
      }
    }

    // Task runtime safepoints (stack-limit check at entry and the cooperative preemption
    // poll on loop backedges) exist only where the task runtime backend exists: other
    // targets have no fiber stacks and do not link the task runtime object.
    std::vector<bool> loop_target(function.blocks.size(), false);
    llvm::AllocaInst* poll_counter = nullptr;
    if (target_.supports_task_runtime()) {
      // Software stack-limit check at each generated function entry keeps fiber recursion
      // above the guard page, where the OS can still deliver the Mulan diagnostic message.
      // The same entry safepoint also runs the cooperative preemption poll.
      llvm::FunctionCallee stack_check = module_->getOrInsertFunction(
          "muc_task_stack_check",
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false));
      builder.CreateCall(stack_check);

      // Loop-backedge safepoint fast path: every loop-header block bumps a volatile local
      // counter and calls the runtime safepoint (stack check + preemption poll) once per 64
      // backedges. Function entries already call muc_task_stack_check directly.
      // Only edges from blocks reachable via normal control flow are candidates: landingpad
      // / cleanup blocks (reachable only through unwind edges) also jump to shared cleanup
      // blocks with lower indices and must not be mistaken for loop backedges.
      std::vector<bool> reachable(function.blocks.size(), false);
      {
        std::vector<std::size_t> worklist;
        reachable.at(function.entry.value()) = true;
        worklist.push_back(function.entry.value());
        auto visit = [&](auto target) {
          if (!reachable.at(target.value())) {
            reachable.at(target.value()) = true;
            worklist.push_back(target.value());
          }
        };
        while (!worklist.empty()) {
          const std::size_t index = worklist.back();
          worklist.pop_back();
          const mir::BasicBlock& block = function.blocks[index];
          if (!block.terminator.has_value()) continue;
          if (const auto* gone = std::get_if<mir::GotoTerminator>(&*block.terminator)) {
            visit(gone->target);
          } else if (const auto* branch =
                         std::get_if<mir::BranchTerminator>(&*block.terminator)) {
            visit(branch->then_block);
            visit(branch->else_block);
          }
        }
      }
      for (std::size_t b = 0; b < function.blocks.size(); ++b) {
        if (!reachable[b]) continue;
        const mir::BasicBlock& block = function.blocks[b];
        if (!block.terminator.has_value()) continue;
        auto mark = [&](auto target) {
          if (target.value() <= b) loop_target[target.value()] = true;
        };
        if (const auto* gone = std::get_if<mir::GotoTerminator>(&*block.terminator)) {
          mark(gone->target);
        } else if (const auto* branch =
                       std::get_if<mir::BranchTerminator>(&*block.terminator)) {
          mark(branch->then_block);
          mark(branch->else_block);
        }
      }
      bool has_loop_target = false;
      for (bool is_target : loop_target) has_loop_target = has_loop_target || is_target;
      if (has_loop_target) {
        // i64 counter (volatile load/store prevents promotion, keeping the poll branch).
        llvm::Type* poll_i64 = llvm::Type::getInt64Ty(context_);
        poll_counter = builder.CreateAlloca(poll_i64, nullptr, "poll.counter");
        builder.CreateStore(llvm::ConstantInt::get(poll_i64, 0), poll_counter);
      }
    }

    current_function_ = &function;
    current_llvm_function_ = llvm_function;
    current_slots_ = &slots;
    current_blocks_ = &blocks;
    const auto subprogram = di_subprograms_.find(function.id.value());
    current_di_subprogram_ =
        subprogram == di_subprograms_.end() ? nullptr : subprogram->second;
    current_di_scopes_.clear();
    if (debug_info_builder_ != nullptr && subprogram != di_subprograms_.end()) {
      const LineColumn position = sources_.line_column(function.span);
      llvm::DIFile* file = debug_file(function.span);
      current_di_scopes_ =
          debug_info_builder_->create_lexical_scopes(function, subprogram->second, file);
      debug_info_builder_->emit_variables(
          function, interner_, slots, subprogram->second, file,
          blocks.at(function.entry.value()), position.line, position.column,
          current_di_scopes_);
    }
    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
      builder.SetInsertPoint(blocks.at(b));
      const mir::BasicBlock& block = function.blocks[b];
      if (!block.stmts.empty() &&
          std::holds_alternative<mir::LandingPadStmt>(block.stmts.front().data) &&
          !live_pad[b]) {
        // A landing pad that no live unwind edge targets (pruned in MIR lowering).
        builder.CreateUnreachable();
        continue;
      }
      if (loop_target[b]) {
        // Loop-header safepoint branch: poll.counter += 1; every 64th backedge calls the
        // runtime safepoint check. A plain per-invocation alloca (promoted to a register
        // by mem2reg); the side-effecting callee keeps the branch alive.
        llvm::Type* poll_i64 = llvm::Type::getInt64Ty(context_);
        llvm::LoadInst* poll_loaded = builder.CreateLoad(poll_i64, poll_counter, "poll.n");
        llvm::Value* poll_next = builder.CreateAdd(
            poll_loaded, llvm::ConstantInt::get(poll_i64, 1), "poll.next");
        builder.CreateStore(poll_next, poll_counter);
        llvm::Value* poll_masked =
            builder.CreateAnd(poll_next, llvm::ConstantInt::get(poll_i64, 63), "poll.mask");
        llvm::Value* poll_hit = builder.CreateICmpEQ(
            poll_masked, llvm::ConstantInt::get(poll_i64, 0), "poll.hit");
        llvm::BasicBlock* poll_slow =
            llvm::BasicBlock::Create(context_, "poll.slow", current_llvm_function_);
        llvm::BasicBlock* poll_cont =
            llvm::BasicBlock::Create(context_, "poll.cont", current_llvm_function_);
        builder.CreateCondBr(poll_hit, poll_slow, poll_cont);
        builder.SetInsertPoint(poll_slow);
        llvm::FunctionCallee safepoint = module_->getOrInsertFunction(
            "muc_task_stack_check",
            llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false));
        builder.CreateCall(safepoint);
        builder.CreateBr(poll_cont);
        builder.SetInsertPoint(poll_cont);
      }
      for (const mir::Stmt& statement : block.stmts) {
        if (const mir::UnwindEdge* edge = statement_unwind_edge(statement);
            edge != nullptr && edge->present) {
          // The statement is lowered as an invoke: its normal path continues in a fresh
          // block, its exceptional path resumes at the landing pad.
          invoke_normal_ = llvm::BasicBlock::Create(context_, "invoke.cont",
                                                    current_llvm_function_);
          invoke_unwind_ = blocks.at(edge->target.value());
        }
        lower_stmt(builder, statement);
        if (invoke_normal_ != nullptr) {
          builder.SetInsertPoint(invoke_normal_);
          invoke_normal_ = nullptr;
          invoke_unwind_ = nullptr;
        }
      }
      lower_terminator(builder, *block.terminator);
    }
    current_function_ = nullptr;
    current_llvm_function_ = nullptr;
    current_slots_ = nullptr;
    current_blocks_ = nullptr;
    current_di_subprogram_ = nullptr;
    current_di_scopes_.clear();
  }


  llvm::Value* Generator::slot(MirLocalId id) {
    return current_slots_->at(id.value());
  }


  TypeId Generator::place_type_at(const mir::Place& place,
                                  std::size_t projection_count) const {
    TypeId current = types_.unqualified(
        current_function_->locals.at(place.local.value()).type);
    for (std::size_t i = 0; i < projection_count && i < place.projections.size(); ++i) {
      const mir::Projection& projection = place.projections[i];
      const TypeId base = types_.unqualified(current);
      if (projection.kind == mir::Projection::Kind::Index ||
          projection.kind == mir::Projection::Kind::DynamicIndex ||
          projection.kind == mir::Projection::Kind::PtrIndex) {
        current = types_.info(base).element;
      } else if (projection.kind == mir::Projection::Kind::Field) {
        current = types_.info(base).fields.at(projection.field).type;
      } else if (projection.kind == mir::Projection::Kind::Deref) {
        if (types_.is_pointer(base) && !types_.is_class(base)) {
          current = types_.info(base).element;
        }
      } else if (projection.kind == mir::Projection::Kind::VariantTag) {
        current = types_.int_type();
      } else if (projection.kind == mir::Projection::Kind::VariantPayload) {
        const TypeInfo& info = types_.info(base);
        current = info.alternatives.at(projection.field)
                      .payload.at(projection.payload_index);
      }
    }
    return current;
  }

  bool Generator::niche_variant_tag_place(const mir::Place& place,
                                          TypeId& variant_type,
                                          mir::Place& payload_place) const {
    if (place.projections.empty() ||
        place.projections.back().kind != mir::Projection::Kind::VariantTag) {
      return false;
    }
    payload_place = place;
    payload_place.projections.pop_back();
    variant_type = place_type_at(payload_place, payload_place.projections.size());
    return types_.is_niche_variant(variant_type);
  }

  llvm::Value* Generator::emit_niche_tag(llvm::IRBuilder<>& builder,
                                         TypeId variant_type,
                                         llvm::Value* payload_address) {
    const TypeId base = types_.unqualified(variant_type);
    const TypeId element = types_.unqualified(types_.info(base).element);
    llvm::Value* value = builder.CreateLoad(type(element), payload_address);
    llvm::Value* first = value;
    if (types_.is_interface_value(element) || types_.is_delegate(element)) {
      first = builder.CreateExtractValue(value, {0});
    }
    llvm::Value* is_null = nullptr;
    if (first->getType()->isPointerTy()) {
      is_null = builder.CreateICmpEQ(
          first, llvm::ConstantPointerNull::get(
                     llvm::cast<llvm::PointerType>(first->getType())));
    } else {
      is_null = builder.CreateICmpEQ(first,
                                     llvm::ConstantInt::get(first->getType(), 0));
    }
    return builder.CreateSelect(
        is_null, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0),
        llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1));
  }

  llvm::Value* Generator::place_address(llvm::IRBuilder<>& builder, const mir::Place& place) {
    llvm::Value* address = slot(place.local);
    TypeId current = current_function_->locals.at(place.local.value()).type;
    llvm::Type* index_type = type(types_.isize_type());
    for (const mir::Projection& projection : place.projections) {
      if (projection.kind == mir::Projection::Kind::Index) {
        llvm::Type* array_type = type(current);
        llvm::Value* index = builder.CreateLoad(index_type, slot(projection.index));
        address = builder.CreateInBoundsGEP(array_type, address,
                                            {llvm::ConstantInt::get(index_type, 0), index});
        current = types_.info(current).element;
      } else if (projection.kind == mir::Projection::Kind::DynamicIndex) {
        llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
        llvm::Value* handle = builder.CreateLoad(
            llvm::PointerType::getUnqual(context_), address);
        llvm::Value* data = builder.CreateGEP(
            i8, handle,
            llvm::ConstantInt::get(index_type,
                                   array_data_offset(types_.info(current).element)));
        llvm::Value* offset = builder.CreateLoad(index_type, slot(projection.index));
        const std::uint64_t element_bytes =
            (types_.info(types_.info(current).element).bits + 7) / 8;
        address = builder.CreateGEP(
            i8, data,
            builder.CreateMul(offset,
                              llvm::ConstantInt::get(index_type, element_bytes)));
        current = types_.info(current).element;
      } else if (projection.kind == mir::Projection::Kind::Field) {
        if (types_.kind(current) == TypeKind::Struct) {
          address = struct_field_address(builder, current, address, projection.field, false);
        } else if (types_.kind(current) == TypeKind::Class) {
          // Object layout starts with the refcount header, hence field + 1.
          address =
              object_address(builder, current, address, projection.field);
        }
        // Union members all start at offset 0, so the address is unchanged.
        current = types_.info(current).fields.at(projection.field).type;
      } else if (projection.kind == mir::Projection::Kind::VariantTag) {
        // Tag is an int at offset 0.
        current = types_.int_type();
      } else if (projection.kind == mir::Projection::Kind::VariantPayload) {
        const TypeInfo& info = types_.info(current);
        const VariantAlt& alt = info.alternatives.at(projection.field);
        const std::uint64_t offset =
            info.payload_offset + alt.payload_offsets.at(projection.payload_index);
        address = builder.CreateGEP(llvm::Type::getInt8Ty(context_), address,
                                    llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                                           offset));
        current = alt.payload.at(projection.payload_index);
      } else if (projection.kind == mir::Projection::Kind::PtrIndex) {
        llvm::Value* pointer = builder.CreateLoad(type(current), address);
        llvm::Value* index = builder.CreateLoad(index_type, slot(projection.index));
        const TypeId element = types_.info(current).element;
        address = builder.CreateInBoundsGEP(type(element), pointer, index);
        current = element;
      } else {
        // The address points at the pointer value; load it and use it as the new address.
        address = builder.CreateLoad(type(current), address);
        if (!types_.is_class(current)) current = types_.info(current).element;
      }
    }
    return address;
  }

}  // namespace codegen_detail
}  // namespace muc
