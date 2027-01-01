// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generator construction, module setup, debug info, and output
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

#include <llvm/ADT/Any.h>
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
#include <llvm/IR/PassInstrumentation.h>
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

  Generator::Generator(const mir::MirUnit& unit, const TypeTable& types, const TargetInfo& target,
            const StringInterner& interner, const SourceManager& sources, OptLevel opt,
            bool debug_info, bool mingw_windows, bool single_thread, bool debug_allocator)
      : unit_(unit),
        types_(types),
        target_(target),
        interner_(interner),
        sources_(sources),
        context_(),
        module_(std::make_unique<llvm::Module>("mulan", context_)),
        opt_(opt),
        debug_info_(debug_info),
        mingw_windows_(mingw_windows),
        debug_allocator_(debug_allocator) {
    atomic_counts_ = !single_thread;
  }

  Generator::~Generator() {
    // DIBuilder references the LLVMContext and unlocks/deletes metadata owned by it.
    // The context is declared after the builders, so without this explicit teardown it
    // would be destroyed first and DIBuilder would touch freed memory (random crashes
    // once optimized debug metadata is present).
    debug_info_builder_.reset();
    di_builder_.reset();
  }


  llvm::DIFile* Generator::debug_file(Span span) {
    if (!span.valid() || span.file.value() >= sources_.file_count()) return nullptr;
    auto [it, inserted] = di_files_.try_emplace(span.file.value(), nullptr);
    if (inserted) {
      const std::filesystem::path path(sources_.file(span.file).path);
      it->second = di_builder_->createFile(path.filename().string(),
                                           path.parent_path().string());
    }
    return it->second;
  }


  void Generator::create_debug_info() {
    if (!debug_info_) return;
    di_builder_ = std::make_unique<llvm::DIBuilder>(*module_);
    module_->addModuleFlag(llvm::Module::Warning, "Debug Info Version",
                           llvm::DEBUG_METADATA_VERSION);
    module_->addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
    Span file_span;
    for (const mir::MirFunction& function : unit_.functions) {
      if (function.span.valid()) {
        file_span = function.span;
        break;
      }
    }
    if (!file_span.valid()) return;
    llvm::DIFile* file = debug_file(file_span);
    if (file == nullptr) return;
    di_compile_unit_ = di_builder_->createCompileUnit(
#if LLVM_VERSION_MAJOR >= 23
        llvm::DISourceLanguageName(llvm::dwarf::DW_LANG_C_plus_plus), file, "muc",
#else
        llvm::dwarf::DW_LANG_C_plus_plus, file, "muc",
#endif
        opt_ != OptLevel::O0, "", 0);
    debug_info_builder_ = std::make_unique<DebugInfoBuilder>(
        types_, *di_builder_, context_, di_compile_unit_, file, sources_,
        [this](Span span) { return debug_file(span); });
    for (const mir::MirDefinedGlobal& global : unit_.defined_globals) {
      const std::string key(interner_.view(global.name));
      const auto found = extern_globals_.find(key);
      if (found == extern_globals_.end()) continue;
      llvm::DIType* type = debug_info_builder_->di_type(global.type);
      if (type == nullptr) continue;
      std::string display = key;
      if (display.starts_with("__mug_u")) {
        std::size_t pos = 7;
        while (pos < display.size() && display[pos] >= '0' && display[pos] <= '9') {
          ++pos;
        }
        if (pos < display.size() && display[pos] == '_') {
          display = display.substr(pos + 1);
        }
      }
      llvm::DIGlobalVariableExpression* expression =
          di_builder_->createGlobalVariableExpression(
              di_compile_unit_, llvm::StringRef(display.data(), display.size()),
              llvm::StringRef(key.data(), key.size()), file, 0, type,
              /*IsLocalToUnit=*/false, /*isDefined=*/true);
      found->second->addDebugInfo(expression);
    }
  }


  void Generator::attach_debug_subprogram(const mir::MirFunction& function,
                               llvm::Function* llvm_function) {
    if (di_builder_ == nullptr || debug_info_builder_ == nullptr || !function.entry.valid()) {
      return;
    }
    llvm::DIFile* file = debug_file(function.span);
    if (file == nullptr) return;
    const std::string_view name = interner_.view(function.name);
    const LineColumn position = sources_.line_column(function.span);
    llvm::DISubroutineType* signature =
        debug_info_builder_->signature(function);
    // A DISubprogram's scope must be the compile unit (or a nested scope), never a DIFile:
    // an illegal scope passes verifyModule but crashes LLVM's -O1+ debug-info passes.
    llvm::DISubprogram* subprogram = di_builder_->createFunction(
        di_compile_unit_, llvm::StringRef(name.data(), name.size()), "", file, position.line,
        signature, position.line, llvm::DINode::FlagZero,
        llvm::DISubprogram::SPFlagDefinition);
    llvm_function->setSubprogram(subprogram);
    di_subprograms_[function.id.value()] = subprogram;
  }


  void Generator::set_debug_location(llvm::IRBuilder<>& builder, Span span) {
    if (current_di_subprogram_ == nullptr || !span.valid()) return;
    const LineColumn position = sources_.line_column(span);
    llvm::DIScope* scope = current_di_subprogram_;
    if (current_function_ != nullptr && !current_di_scopes_.empty()) {
      const std::uint32_t id = debug_scope_for_span(*current_function_, span);
      if (id < current_di_scopes_.size() && current_di_scopes_[id] != nullptr) {
        scope = current_di_scopes_[id];
      }
    }
    builder.SetCurrentDebugLocation(llvm::DILocation::get(
        context_, position.line, position.column, scope));
  }


  bool Generator::build() {
    initialize_targets();

    // MinGW links against ___chkstk_ms while the MSVC environment expects __chkstk;
    // emit the GNU environment when the host linker is MinGW. Type layout and symbol
    // mangling are identical on x64 COFF, so TargetInfo stays the authority.
    std::string codegen_triple = target_.triple;
    if (target_.os == Os::Windows && mingw_windows_) {
      codegen_triple = std::string(arch_name(target_.arch)) + "-pc-windows-gnu";
    }
#if LLVM_VERSION_MAJOR >= 21
    const llvm::Triple triple(codegen_triple);
#else
    const llvm::StringRef triple(codegen_triple);
#endif
    std::string lookup_error;
    const llvm::Target* llvm_target = llvm::TargetRegistry::lookupTarget(triple, lookup_error);
    if (llvm_target == nullptr) {
      return fail("no LLVM target for '" + target_.triple + "': " + lookup_error);
    }
    llvm::TargetOptions options;
    // GNU-on-Windows uses SEH unwind tables; the runtime's shim personality consumes them.
    if (unit_.unwind_exceptions && target_.os == Os::Windows) {
      options.ExceptionModel = llvm::ExceptionHandling::WinEH;
    }
    // Linux host compilers commonly link executables as PIE by default.
    std::optional<llvm::Reloc::Model> relocation;
    if (target_.os == Os::Linux) relocation = llvm::Reloc::PIC_;
    // The target machine defaults to Default (O2) codegen; without this mapping
    // `-O0` would still run optimized instruction selection/DAG combines.
    const llvm::CodeGenOptLevel codegen_level =
        opt_ == OptLevel::O0   ? llvm::CodeGenOptLevel::None
        : opt_ == OptLevel::O1 ? llvm::CodeGenOptLevel::Less
        : opt_ == OptLevel::O2 ? llvm::CodeGenOptLevel::Default
                               : llvm::CodeGenOptLevel::Aggressive;
    machine_.reset(llvm_target->createTargetMachine(triple, "", "", options, relocation,
                                                    std::nullopt, codegen_level));
    if (!machine_) return fail("cannot create a target machine for '" + target_.triple + "'");

    llvm_layout_ = machine_->createDataLayout().getStringRepresentation();
    if (!data_layout_matches(target_.data_layout, llvm_layout_)) {
      return fail("internal: TargetInfo data layout does not match LLVM\n  TargetInfo: " +
                  target_.data_layout + "\n  LLVM:       " + llvm_layout_);
    }
    module_->setTargetTriple(triple);
    module_->setDataLayout(llvm_layout_);
    create_runtime();
    create_eh_runtime();
    create_unit_init_reporter();
    for (const mir::MirDefinedGlobal& global : unit_.defined_globals) {
      extern_global(global.name, global.type);
    }
    if (unit_.entry_main.valid() && !unit_.unit_init_order.empty()) {
      unit_init_guard_ = new llvm::GlobalVariable(
          *module_, llvm::Type::getInt8Ty(context_), false,
          llvm::GlobalValue::InternalLinkage,
          llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0),
          "__muc_unit_initializing");
    }

    create_debug_info();
    for (const mir::MirFunction& function : unit_.functions) build_function_declaration(function);
    for (const mir::MirFunction& function : unit_.functions) {
      if (function.entry.valid()) build_function_body(function);
    }
    if (!build_entry_wrapper()) return false;
    if (di_builder_ != nullptr) di_builder_->finalize();

    if (!verify_module()) return false;
    if (opt_ != OptLevel::O0) {
      optimize_module();
      if (!verify_module()) return false;
      // An oversized function keeps optnone for the backend; return allocation / scheduling
      // for the whole module would still run the O2 machine passes over it.
      if (oversized_function_) machine_->setOptLevel(llvm::CodeGenOptLevel::None);
    }
    // Statement lowering records unsupported constructs without aborting the walk; surface
    // them before the module is accepted.
    if (!error_.empty()) return false;
    return true;
  }


  bool Generator::build_entry_wrapper() {
    if (!unit_.entry_main.valid() || unit_.unit_init_order.empty()) return true;
    if (llvm_entry_main_ == nullptr ||
        unit_.entry_main.value() >= unit_.functions.size()) {
      return fail("internal: missing entry point for unit initialization");
    }
    const mir::MirFunction& entry = unit_.functions[unit_.entry_main.value()];
    llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
    llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    std::vector<llvm::Type*> wrapper_params;
    for (MirLocalId param : entry.params) {
      wrapper_params.push_back(type(entry.locals[param.value()].type));
    }
    auto* wrapper_type =
        llvm::FunctionType::get(i32, wrapper_params, false);
    llvm::Function* wrapper = llvm::Function::Create(
        wrapper_type, llvm::GlobalValue::ExternalLinkage, "main", *module_);
    wrapper->addFnAttr(llvm::Attribute::UWTable);
    wrapper->addFnAttr("frame-pointer", "all");
    llvm::BasicBlock* entry_block =
        llvm::BasicBlock::Create(context_, "entry", wrapper);
    llvm::IRBuilder<> builder(entry_block);
    if (unit_init_guard_ == nullptr) {
      unit_init_guard_ = new llvm::GlobalVariable(
          *module_, i8, false, llvm::GlobalValue::InternalLinkage,
          llvm::ConstantInt::get(i8, 0), "__muc_unit_initializing");
    }
    builder.CreateStore(llvm::ConstantInt::get(i8, 1), unit_init_guard_);
    llvm::FunctionCallee atexit_fn = module_->getOrInsertFunction(
        "atexit", llvm::FunctionType::get(i32, {ptr}, false));
    if (debug_allocator_ && leak_report_register_ != nullptr) {
      builder.CreateCall(leak_report_register_, {});
    }
    for (const mir::MirUnit::UnitInit& init : unit_.unit_init_order) {
      if (init.init.valid() && init.init.value() < llvm_functions_.size()) {
        builder.CreateCall(llvm_functions_.at(init.init.value()), {});
      }
      if (init.cleanup.valid() && init.cleanup.value() < llvm_functions_.size()) {
        builder.CreateCall(atexit_fn,
                           {llvm_functions_.at(init.cleanup.value())});
      }
    }
    builder.CreateStore(llvm::ConstantInt::get(i8, 0), unit_init_guard_);
    std::vector<llvm::Value*> args;
    args.reserve(entry.params.size());
    for (std::size_t i = 0; i < entry.params.size(); ++i) {
      args.push_back(wrapper->getArg(static_cast<unsigned>(i)));
    }
    llvm::Value* result = builder.CreateCall(llvm_entry_main_, args);
    builder.CreateRet(result);
    return true;
  }

  void Generator::check_unit_init_task_guard(llvm::IRBuilder<>& builder) {
    if (unit_init_guard_ == nullptr || current_llvm_function_ == nullptr) return;
    llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
    llvm::Value* flag = builder.CreateLoad(i8, unit_init_guard_);
    llvm::BasicBlock* fail_block = llvm::BasicBlock::Create(
        context_, "init.task", current_llvm_function_);
    llvm::BasicBlock* continue_block = llvm::BasicBlock::Create(
        context_, "init.ok", current_llvm_function_);
    builder.CreateCondBr(
        builder.CreateICmpNE(flag, llvm::ConstantInt::get(i8, 0)), fail_block,
        continue_block);
    builder.SetInsertPoint(fail_block);
    llvm::Value* message = builder.CreateGlobalString(
        "muc: task creation during unit initialization\n", ".muc.str", 0,
        module_.get());
    llvm::Value* format =
        builder.CreateGlobalString("%s", ".muc.str", 0, module_.get());
    builder.CreateCall(printf_, {format, message});
    builder.CreateCall(
        fflush_, {llvm::ConstantPointerNull::get(
                     llvm::PointerType::getUnqual(context_))});
    builder.CreateCall(abort_);
    builder.CreateUnreachable();
    builder.SetInsertPoint(continue_block);
  }


  [[nodiscard]] std::string Generator::ir() const {
    std::string text;
    llvm::raw_string_ostream stream(text);
    module_->print(stream, nullptr);
    stream.flush();
    return text;
  }


  bool Generator::write_object(const std::filesystem::path& path) {
    std::error_code ec;
    llvm::raw_fd_ostream output(path.string(), ec, llvm::sys::fs::OF_None);
    if (ec) return fail("cannot open object file '" + path.string() + "': " + ec.message());

    llvm::legacy::PassManager passes;
#if LLVM_VERSION_MAJOR >= 18
    constexpr auto object_file = llvm::CodeGenFileType::ObjectFile;
#else
    constexpr auto object_file = llvm::CGFT_ObjectFile;
#endif
    if (machine_->addPassesToEmitFile(passes, output, nullptr, object_file)) {
      return fail("this target cannot emit object files");
    }
    passes.run(*module_);
    output.close();
    if (output.has_error()) {
      // raw_fd_ostream's destructor calls reportFatalUsageError when the error flag is
      // still set; clear it so the driver can report the failure as a normal diagnostic.
      const std::string message = output.error().message();
      output.clear_error();
      return fail("failed while writing object file '" + path.string() + "': " + message);
    }
    return true;
  }


  [[nodiscard]] const std::string& Generator::error() const { return error_; }


  [[nodiscard]] const std::string& Generator::llvm_layout() const { return llvm_layout_; }


  bool Generator::verify_module() {
    std::string verify_error;
    llvm::raw_string_ostream verify_stream(verify_error);
    // Passing the flag also verifies the debug-info metadata: an illegal scope (or any other
    // malformed debug node) must fail here instead of crashing an optimizer pass later.
    bool broken_debug_info = false;
    const bool broken = llvm::verifyModule(*module_, &verify_stream, &broken_debug_info);
    if (!broken && !broken_debug_info) return true;
    verify_stream.flush();
    if (std::getenv("MUC_DUMP_IR_ON_FAIL") != nullptr) {
      module_->print(llvm::errs(), nullptr);
    }
    if (broken_debug_info) {
      return fail("generated module failed debug info verification:\n" + verify_error);
    }
    return fail("generated module failed verification:\n" + verify_error);
  }


  namespace {
  // LLVM's O1+ pipelines have superlinear cost on a single giant function: memcpyopt's
  // MemorySSA rewriting and the SLP vectorizer can take minutes on a generated function
  // with tens of thousands of blocks, and O2 backend passes scale the same way. Above
  // this instruction budget the function keeps optnone for both middle-end and backend;
  // the rest of the module still runs the selected optimization level normally.
  constexpr unsigned kOversizedFunctionInstructions = 50000;
  }  // namespace


  void Generator::optimize_module() {
    llvm::LoopAnalysisManager loop_analyses;
    llvm::FunctionAnalysisManager function_analyses;
    llvm::CGSCCAnalysisManager cgscc_analyses;
    llvm::ModuleAnalysisManager module_analyses;
    llvm::PassInstrumentationCallbacks pic;
    pic.registerShouldRunOptionalPassCallback([](llvm::StringRef pass_name, llvm::Any ir) {
      if (pass_name == "tailcallelim" ||
          pass_name.contains_insensitive("tailcallelim")) {
        if (const auto* function = llvm::any_cast<const llvm::Function*>(&ir)) {
          return (*function)->isDeclaration();
        }
        return false;
      }
      if (const auto* function = llvm::any_cast<const llvm::Function*>(&ir)) {
        return !(*function)->hasOptNone();
      }
      return true;
    });
    llvm::PassBuilder builder(machine_.get(), llvm::PipelineTuningOptions(), std::nullopt,
                              &pic);
    builder.registerModuleAnalyses(module_analyses);
    builder.registerCGSCCAnalyses(cgscc_analyses);
    builder.registerFunctionAnalyses(function_analyses);
    builder.registerLoopAnalyses(loop_analyses);
    builder.crossRegisterProxies(loop_analyses, function_analyses, cgscc_analyses,
                                 module_analyses);
    llvm::OptimizationLevel level = llvm::OptimizationLevel::O2;
    switch (opt_) {
      case OptLevel::O0: level = llvm::OptimizationLevel::O0; break;
      case OptLevel::O1: level = llvm::OptimizationLevel::O1; break;
      case OptLevel::O2: level = llvm::OptimizationLevel::O2; break;
      case OptLevel::O3: level = llvm::OptimizationLevel::O3; break;
    }
    llvm::ModulePassManager passes =
        level == llvm::OptimizationLevel::O0
            ? builder.buildO0DefaultPipeline(level)
            : builder.buildPerModuleDefaultPipeline(level);
    // Mark oversized functions optnone + noinline so the instrumented pipeline skips
    // every function pass on them (and the backend lowers them at O0). The attributes
    // stay for object emission; semantics are unchanged.
    for (llvm::Function& function : *module_) {
      if (function.isDeclaration()) continue;
      if (function.getInstructionCount() > kOversizedFunctionInstructions) {
        function.addFnAttr(llvm::Attribute::OptimizeNone);
        function.addFnAttr(llvm::Attribute::NoInline);
        oversized_function_ = true;
      }
    }
    passes.run(*module_, module_analyses);
  }


  void Generator::initialize_targets() {
    static const bool initialized = [] {
      // TargetInfo accepts every architecture in the supported matrix, not only the
      // architecture running the compiler. Register every LLVM target that this build linked.
      llvm::InitializeAllTargetInfos();
      llvm::InitializeAllTargets();
      llvm::InitializeAllTargetMCs();
      llvm::InitializeAllAsmPrinters();
      llvm::InitializeAllAsmParsers();
      return true;
    }();
    (void)initialized;
  }


  bool Generator::fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }


  [[nodiscard]] llvm::Type* Generator::type(TypeId id) {
    const TypeInfo& info = types_.info(id);
    switch (info.kind) {
      case TypeKind::Void: return llvm::Type::getVoidTy(context_);
      case TypeKind::Bool:
      case TypeKind::Byte:
      case TypeKind::Char: return llvm::Type::getInt8Ty(context_);
      case TypeKind::Short:
      case TypeKind::UShort: return llvm::Type::getInt16Ty(context_);
      case TypeKind::Int:
      case TypeKind::UInt: return llvm::Type::getInt32Ty(context_);
      case TypeKind::Long:
      case TypeKind::ULong: return llvm::Type::getInt64Ty(context_);
      case TypeKind::USize:
      case TypeKind::ISize:
        return llvm::Type::getIntNTy(context_, static_cast<unsigned>(info.bits));
      case TypeKind::Float: return llvm::Type::getFloatTy(context_);
      case TypeKind::Double: return llvm::Type::getDoubleTy(context_);
      case TypeKind::Null:
      case TypeKind::Pointer: return llvm::PointerType::getUnqual(context_);
      case TypeKind::TypeInfo: return llvm::Type::getInt64Ty(context_);
      case TypeKind::Const: return type(info.element);
      // Builder-local variables are substituted before HIR is finalized.
      case TypeKind::Inference: return llvm::Type::getInt8Ty(context_);
      case TypeKind::Array:
        return llvm::ArrayType::get(type(info.element), static_cast<std::uint64_t>(info.length));
      case TypeKind::Class: return llvm::PointerType::getUnqual(context_);
      case TypeKind::Weak: return llvm::PointerType::getUnqual(context_);
      case TypeKind::DynamicInterface:
      case TypeKind::Interface:
        return llvm::StructType::get(context_,
                                     {llvm::PointerType::getUnqual(context_),
                                      llvm::PointerType::getUnqual(context_),
                                      llvm::Type::getInt64Ty(context_)});
      case TypeKind::Struct: {
        std::vector<llvm::Type*> fields;
        fields.reserve(info.fields.size());
        for (const StructField& field : info.fields) fields.push_back(type(field.type));
        llvm::StructType* struct_type = llvm::StructType::get(context_, fields, info.packed);
        // align(N)/packed padding can exceed LLVM's natural size; pad with bytes so array
        // strides and sizeof agree with the layout facts.
        const std::uint64_t want = (info.bits + 7) / 8;
        const std::uint64_t have = module_->getDataLayout().getTypeAllocSize(struct_type);
        if (want > have) {
          fields.push_back(
              llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), want - have));
          struct_type = llvm::StructType::get(context_, fields, info.packed);
        }
        return struct_type;
      }
      case TypeKind::Enum:
        return llvm::Type::getIntNTy(context_, static_cast<unsigned>(info.bits));
      case TypeKind::Union:
      case TypeKind::Variant:
        if (info.kind == TypeKind::Variant && info.is_niche_variant) {
          return type(info.element);
        }
        {
          const std::uint64_t bytes = (info.bits + 7) / 8;
          const std::uint32_t alignment = info.align == 0 ? 1 : info.align;
          // Raw aggregate storage must keep the Mulan alignment in the LLVM type as well:
          // struct fields are accessed by their Mulan byte offsets, while aggregate
          // copies/returns use LLVM's natural layout. A byte array would lose the alignment
          // and shift later fields in copies (for example bool + variant + long).
          std::uint32_t element_bits = alignment * 8;
          if (element_bits > 128) element_bits = 128;
          if (element_bits < 8 || element_bits % 8 != 0 || bytes % (element_bits / 8) != 0) {
            return llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), bytes);
          }
          return llvm::ArrayType::get(
              llvm::IntegerType::get(context_, element_bits), bytes / (element_bits / 8));
        }
      case TypeKind::FunctionPointer:
      case TypeKind::DynamicArray: return llvm::PointerType::getUnqual(context_);
      case TypeKind::Delegate:
        return llvm::StructType::get(context_,
                                     {llvm::PointerType::getUnqual(context_),
                                      llvm::PointerType::getUnqual(context_)});
      case TypeKind::Self:
      case TypeKind::Error: break;
    }
    fail("internal: cannot lower type '" + std::string(types_.name(id)) + "' to LLVM");
    return llvm::Type::getInt8Ty(context_);
  }


  [[nodiscard]] bool Generator::is_float(TypeId id) const { return types_.is_float(id); }


  [[nodiscard]] bool Generator::is_signed(TypeId id) const {
    return types_.is_signed_integer(id) || types_.is_signed_enum(id);
  }


  llvm::Constant* Generator::constant_from_bytes(llvm::Type* storage, TypeId type_id,
                                                  const std::vector<std::uint8_t>& bytes,
                                                  std::size_t& offset) {
    const TypeId base = types_.unqualified(type_id);
    const TypeInfo& info = types_.info(base);
    const auto read_little = [&](std::size_t count, std::uint64_t& value) -> bool {
      if (offset + count > bytes.size()) return false;
      value = 0;
      for (std::size_t i = 0; i < count; ++i) {
        value |= static_cast<std::uint64_t>(bytes[offset + i]) << (8 * i);
      }
      offset += count;
      return true;
    };
    switch (info.kind) {
      case TypeKind::Array: {
        std::vector<llvm::Constant*> elements;
        elements.reserve(static_cast<std::size_t>(info.length));
        llvm::Type* element_storage = type(info.element);
        for (std::uint64_t i = 0; i < info.length; ++i) {
          elements.push_back(constant_from_bytes(element_storage, info.element, bytes, offset));
        }
        return llvm::ConstantArray::get(
            llvm::ArrayType::get(element_storage, static_cast<std::uint64_t>(info.length)),
            elements);
      }
      case TypeKind::Bool:
      case TypeKind::Byte:
      case TypeKind::Char:
      case TypeKind::Short:
      case TypeKind::UShort:
      case TypeKind::Int:
      case TypeKind::UInt:
      case TypeKind::Long:
      case TypeKind::ULong:
      case TypeKind::USize:
      case TypeKind::ISize:
      case TypeKind::Enum: {
        std::uint64_t value = 0;
        const std::size_t width = static_cast<std::size_t>((info.bits + 7) / 8);
        if (!read_little(width, value)) {
          fail("internal: truncated global byte initializer");
          return llvm::Constant::getNullValue(storage);
        }
        return int_constant(storage, value);
      }
      case TypeKind::Float: {
        std::uint64_t bits = 0;
        if (!read_little(4, bits)) {
          fail("internal: truncated float global initializer");
          return llvm::Constant::getNullValue(storage);
        }
        const std::uint32_t raw = static_cast<std::uint32_t>(bits);
        float value = 0.0f;
        std::memcpy(&value, &raw, sizeof(value));
        return llvm::ConstantFP::get(storage, value);
      }
      case TypeKind::Double: {
        std::uint64_t bits = 0;
        if (!read_little(8, bits)) {
          fail("internal: truncated double global initializer");
          return llvm::Constant::getNullValue(storage);
        }
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        return llvm::ConstantFP::get(storage, value);
      }
      default:
        fail("internal: unsupported type in global byte initializer");
        return llvm::Constant::getNullValue(storage);
    }
  }


  llvm::GlobalVariable* Generator::extern_global(InternedString name, TypeId type_id) {
    const std::string key = std::string(interner_.view(name));
    if (const auto found = extern_globals_.find(key); found != extern_globals_.end()) {
      return found->second;
    }
    // Exported variables are defined here; extern imports stay external.
    llvm::Constant* initializer = nullptr;
    bool is_const = false;
    for (const mir::MirDefinedGlobal& global : unit_.defined_globals) {
      if (interner_.view(global.name) == key) {
        llvm::Type* storage = type(global.type);
        is_const = global.is_const;
        using Kind = mir::MirGlobalInitializer::Kind;
        switch (global.initializer.kind) {
          case Kind::Integer:
          case Kind::Bool:
          case Kind::Char:
            initializer = int_constant(storage, global.initializer.bits);
            break;
          case Kind::Float: {
            double value = 0.0;
            std::memcpy(&value, &global.initializer.bits, sizeof(value));
            initializer = llvm::ConstantFP::get(storage, value);
            break;
          }
          case Kind::Null:
            initializer = llvm::Constant::getNullValue(storage);
            break;
          case Kind::Bytes: {
            std::size_t offset = 0;
            initializer =
                constant_from_bytes(storage, global.type, global.initializer.bytes, offset);
            break;
          }
          case Kind::None:
          default:
            initializer = llvm::Constant::getNullValue(storage);
            break;
        }
        break;
      }
    }
    auto* global = new llvm::GlobalVariable(
        *module_, type(type_id), is_const, llvm::GlobalValue::ExternalLinkage, initializer,
        key);
    extern_globals_[key] = global;
    return global;
  }


  llvm::Value* Generator::string_literal(std::string_view text) {
    return llvm::IRBuilder<>(context_).CreateGlobalString(text, ".muc.str", 0, module_.get());
  }


  [[nodiscard]] std::pair<std::string, int> Generator::source_location(Span span) const {
    if (!span.valid()) return {"<unknown>", 0};
    const LineColumn position = sources_.line_column(span);
    return {sources_.file(span.file).path, static_cast<int>(position.line)};
  }


  llvm::BasicBlock* Generator::block_at(BlockId id) { return current_blocks_->at(id.value()); }

}  // namespace codegen_detail
}  // namespace muc
