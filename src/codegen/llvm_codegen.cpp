// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the LLVM code generator
// not:       see codegen/llvm_codegen.hpp
// pass:      codegen
// concept:   LLVM codegen

#include "codegen/llvm_codegen.hpp"

#include <cstdint>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <algorithm>
#include <array>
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

#include "base/string_interner.hpp"
#include "codegen/debug_info.hpp"

namespace muc {
namespace {

class Generator {
 public:
  Generator(const mir::MirUnit& unit, const TypeTable& types, const TargetInfo& target,
            const StringInterner& interner, const SourceManager& sources, OptLevel opt,
            bool debug_info, bool mingw_windows)
      : unit_(unit),
        types_(types),
        target_(target),
        interner_(interner),
        sources_(sources),
        context_(),
        module_(std::make_unique<llvm::Module>("mulan", context_)),
        opt_(opt),
        debug_info_(debug_info),
        mingw_windows_(mingw_windows) {}

  llvm::DIFile* debug_file(Span span) {
    if (!span.valid() || span.file.value() >= sources_.file_count()) return nullptr;
    auto [it, inserted] = di_files_.try_emplace(span.file.value(), nullptr);
    if (inserted) {
      const std::filesystem::path path(sources_.file(span.file).path);
      it->second = di_builder_->createFile(path.filename().string(),
                                           path.parent_path().string());
    }
    return it->second;
  }

  void create_debug_info() {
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
        types_, *di_builder_, context_, di_compile_unit_, file, sources_);
  }

  void attach_debug_subprogram(const mir::MirFunction& function,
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
    llvm::DISubprogram* subprogram = di_builder_->createFunction(
        file, llvm::StringRef(name.data(), name.size()), "", file, position.line,
        signature, position.line, llvm::DINode::FlagZero,
        llvm::DISubprogram::SPFlagDefinition);
    llvm_function->setSubprogram(subprogram);
    di_subprograms_[function.id.value()] = subprogram;
  }

  void set_debug_location(llvm::IRBuilder<>& builder, Span span) {
    if (current_di_subprogram_ == nullptr || !span.valid()) return;
    const LineColumn position = sources_.line_column(span);
    builder.SetCurrentDebugLocation(llvm::DILocation::get(
        context_, position.line, position.column, current_di_subprogram_));
  }

  bool build() {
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
    for (const mir::MirDefinedGlobal& global : unit_.defined_globals) {
      extern_global(global.name, global.type);
    }

    create_debug_info();
    for (const mir::MirFunction& function : unit_.functions) build_function_declaration(function);
    for (const mir::MirFunction& function : unit_.functions) {
      if (function.entry.valid()) build_function_body(function);
    }
    if (di_builder_ != nullptr) di_builder_->finalize();

    if (!verify_module()) return false;
    if (opt_ != OptLevel::O0) {
      optimize_module();
      if (!verify_module()) return false;
    }
    return true;
  }

  [[nodiscard]] std::string ir() const {
    std::string text;
    llvm::raw_string_ostream stream(text);
    module_->print(stream, nullptr);
    stream.flush();
    return text;
  }

  bool write_object(const std::filesystem::path& path) {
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

  [[nodiscard]] const std::string& error() const { return error_; }
  [[nodiscard]] const std::string& llvm_layout() const { return llvm_layout_; }

 private:
  bool verify_module() {
    std::string verify_error;
    llvm::raw_string_ostream verify_stream(verify_error);
    if (!llvm::verifyModule(*module_, &verify_stream)) return true;
    verify_stream.flush();
    if (std::getenv("MUC_DUMP_IR_ON_FAIL") != nullptr) {
      module_->print(llvm::errs(), nullptr);
    }
    return fail("generated module failed verification:\n" + verify_error);
  }

  void optimize_module() {
    llvm::LoopAnalysisManager loop_analyses;
    llvm::FunctionAnalysisManager function_analyses;
    llvm::CGSCCAnalysisManager cgscc_analyses;
    llvm::ModuleAnalysisManager module_analyses;
    llvm::PassBuilder builder(machine_.get());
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
    passes.run(*module_, module_analyses);
  }

  static void initialize_targets() {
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

  bool fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }

  [[nodiscard]] llvm::Type* type(TypeId id) {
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
      case TypeKind::Const: return type(info.element);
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
      case TypeKind::Enum: return llvm::Type::getInt32Ty(context_);
      case TypeKind::Union:
      case TypeKind::Variant:
        return llvm::ArrayType::get(llvm::Type::getInt8Ty(context_),
                                    (info.bits + 7) / 8);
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

  [[nodiscard]] bool is_float(TypeId id) const { return types_.is_float(id); }
  [[nodiscard]] bool is_signed(TypeId id) const { return types_.is_signed_integer(id); }

  void build_function_declaration(const mir::MirFunction& function) {
    const bool c_abi = function.is_extern || function.is_export;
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
    llvm::Function* llvm_function = nullptr;
    if (llvm::Function* existing = module_->getFunction(interner_.view(function.name));
        existing != nullptr && existing->getFunctionType() == function_type) {
      llvm_function = existing;
    } else {
      llvm_function = llvm::Function::Create(
          function_type, llvm::GlobalValue::ExternalLinkage, interner_.view(function.name),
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
    llvm_functions_.push_back(llvm_function);
  }

  void build_function_body(const mir::MirFunction& function) {
    llvm::Function* llvm_function = llvm_functions_.at(function.id.value());
    std::vector<llvm::BasicBlock*> blocks;
    blocks.reserve(function.blocks.size());
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
      blocks.push_back(
          llvm::BasicBlock::Create(context_, "bb" + std::to_string(i), llvm_function));
    }

    llvm::IRBuilder<> builder(context_);
    builder.SetInsertPoint(blocks.at(function.entry.value()));

    std::vector<llvm::AllocaInst*> slots(function.locals.size(), nullptr);
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      const std::string name = local.is_temp ? "t" + std::to_string(i)
                                             : std::string(interner_.view(local.name));
      slots[i] = builder.CreateAlloca(type(local.type), nullptr, name);
      const std::uint32_t align = types_.info(local.type).align;
      slots[i]->setAlignment(llvm::Align(align == 0 ? 1 : align));
    }

    const bool c_abi = function.is_extern || function.is_export;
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

    current_function_ = &function;
    current_llvm_function_ = llvm_function;
    current_slots_ = &slots;
    current_blocks_ = &blocks;
    const auto subprogram = di_subprograms_.find(function.id.value());
    current_di_subprogram_ =
        subprogram == di_subprograms_.end() ? nullptr : subprogram->second;
    if (debug_info_builder_ != nullptr && subprogram != di_subprograms_.end()) {
      const LineColumn position = sources_.line_column(function.span);
      debug_info_builder_->emit_variables(
          function, interner_, slots, subprogram->second, debug_file(function.span),
          blocks.at(function.entry.value()), position.line, position.column);
    }
    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
      builder.SetInsertPoint(blocks.at(b));
      const mir::BasicBlock& block = function.blocks[b];
      for (const mir::Stmt& statement : block.stmts) lower_stmt(builder, statement);
      lower_terminator(builder, *block.terminator);
    }
    current_function_ = nullptr;
    current_llvm_function_ = nullptr;
    current_slots_ = nullptr;
    current_blocks_ = nullptr;
    current_di_subprogram_ = nullptr;
  }

  llvm::Value* slot(MirLocalId id) {
    return current_slots_->at(id.value());
  }

  llvm::Value* place_address(llvm::IRBuilder<>& builder, const mir::Place& place) {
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
            i8, handle, llvm::ConstantInt::get(index_type, 24));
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

  llvm::Value* iface_vtable(const mir::MirUnit::Conformance& conformance) {
    const std::uint64_t key =
        (static_cast<std::uint64_t>(conformance.concrete.value()) << 32) |
        conformance.interface_type.value();
    const auto cached = iface_tables_.find(key);
    if (cached != iface_tables_.end()) return cached->second;
    std::vector<llvm::Constant*> slots;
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

  // Returns the itable for a runtime class tag; null when the class does not conform.
  llvm::Function* iface_table(TypeId interface_type) {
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

  // Per-class drop: decrement the refcount; at zero run the user destructor, drop class-typed
  // fields, then free the object.
  llvm::Function* class_drop(TypeId id) {
    const auto found = drop_functions_.find(id.value());
    if (found != drop_functions_.end()) return found->second;

    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    llvm::Type* void_type = llvm::Type::getVoidTy(context_);
    llvm::Function* function = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false), llvm::Function::ExternalLinkage,
        "muc_rt_drop_" + std::to_string(id.value()), *module_);
    drop_functions_[id.value()] = function;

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
    const auto [strong, weak] = load_rc_counts(builder, object);
    llvm::Value* next = builder.CreateSub(
        strong, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1));
    builder.CreateStore(pack_rc_counts(builder, next, weak), object);
    builder.CreateCondBr(
        builder.CreateICmpEQ(next, llvm::ConstantInt::get(
                                       llvm::Type::getInt32Ty(context_), 0)),
        destroy, done);

    builder.SetInsertPoint(destroy);
    const std::string dtor_name = std::string(types_.name(id)) + ".__dtor";
    for (std::size_t i = 0; i < unit_.functions.size(); ++i) {
      if (std::string(interner_.view(unit_.functions[i].name)) == dtor_name) {
        builder.CreateCall(llvm_functions_[i], {object});
        break;
      }
    }
    for (std::size_t i = 0; i < types_.info(id).fields.size(); ++i) {
      const TypeId field_type = types_.info(id).fields[i].type;
      llvm::Value* field_address =
          object_address(builder, id, object, static_cast<std::uint32_t>(i));
      emit_release_at(builder, field_type, field_address);
    }
    builder.CreateCondBr(
        builder.CreateICmpEQ(weak, llvm::ConstantInt::get(
                                       llvm::Type::getInt32Ty(context_), 0)),
        free_block, done);
    builder.SetInsertPoint(free_block);
    builder.CreateCall(free_, {object});
    builder.CreateBr(done);

    builder.SetInsertPoint(done);
    builder.CreateRetVoid();
    return function;
  }

  // Whether a whole aggregate value (variant / struct / static array) owns managed handles
  // and therefore needs a per-type tag-aware lifecycle helper. Handle-typed and POD values
  // are answered by needs_lifecycle directly and never reach the helpers. The type table
  // cannot see user destructors, so a nested leaf dtor also forces the helper.
  [[nodiscard]] bool value_has_dtor(TypeId id) const {
    if (!types_.valid(id)) return false;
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

  [[nodiscard]] bool aggregate_lifecycle(TypeId id) const {
    if (!types_.needs_lifecycle(id) && !value_has_dtor(id)) return false;
    const TypeKind k = types_.kind(id);
    return k == TypeKind::Variant || k == TypeKind::Struct || k == TypeKind::Array;
  }

  llvm::Value* operand_address(llvm::IRBuilder<>& builder, const mir::Operand& value) {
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

  static llvm::Value* data_pointer_of(llvm::IRBuilder<>& builder, llvm::Value* value) {
    return builder.CreateExtractValue(value, {0});
  }

  // Address of the active-borrow word: class objects carry it after their fields,
  // dynamic arrays at [rc, len, borrow, data].
  llvm::Value* borrow_word_address(llvm::IRBuilder<>& builder, TypeId type_id,
                                   llvm::Value* handle) {
    const std::uint64_t offset =
        types_.is_class(type_id) ? types_.info(type_id).borrow_offset : 16;
    return builder.CreateGEP(llvm::Type::getInt8Ty(context_), handle,
                             llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), offset));
  }

  // Release the managed subtree stored at `addr` (pointer to a slot of `type_id`).
  void emit_release_at(llvm::IRBuilder<>& builder, TypeId type_id, llvm::Value* addr) {
    if (aggregate_lifecycle(type_id)) {
      builder.CreateCall(aggregate_release_fn(type_id), {addr});
      return;
    }
    if (!types_.needs_lifecycle(type_id)) return;
    llvm::Value* value = builder.CreateLoad(type(type_id), addr);
    if (types_.is_weak(type_id)) {
      builder.CreateCall(weak_release_hook_, {value});
      return;
    }
    if (types_.is_delegate(type_id)) {
      builder.CreateCall(env_release_hook_,
                         {builder.CreateExtractValue(value, {1})});
      return;
    }
    if (types_.is_dynamic_array(type_id)) {
      const TypeId element = types_.info(type_id).element;
      llvm::Value* element_size = llvm::ConstantInt::get(
          llvm::Type::getInt64Ty(context_), (types_.info(element).bits + 7) / 8);
      const bool struct_dtor = types_.kind(element) == TypeKind::Struct &&
                               unit_.destructors.contains(element.value());
      const bool element_aggregate = !struct_dtor && aggregate_lifecycle(element);
      const bool interface_element = types_.is_interface_value(element);
      llvm::Function* hook =
          struct_dtor || element_aggregate
              ? array_release_struct_hook_
              : interface_element ? array_release_interface_hook_
                                  : array_release_hook_;
      llvm::Value* element_drop =
          struct_dtor
              ? static_cast<llvm::Value*>(
                    llvm_functions_.at(unit_.destructors.at(element.value()).value()))
              : types_.is_class(element)
                          ? static_cast<llvm::Value*>(class_drop(element))
                          : element_aggregate
                                ? static_cast<llvm::Value*>(aggregate_release_fn(element))
                                : llvm::ConstantPointerNull::get(
                                      llvm::PointerType::getUnqual(context_));
      builder.CreateCall(
          hook, {value, element_size, element_drop,
                 llvm::ConstantInt::get(
                     llvm::Type::getInt64Ty(context_), 24)});
      return;
    }
    if (types_.is_interface_value(type_id)) {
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
                            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)));
      builder.CreateCall(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                  {llvm::PointerType::getUnqual(context_)}, false),
          drop_fn, {data_pointer_of(builder, value)});
      builder.CreateBr(done_block);
      builder.SetInsertPoint(done_block);
      return;
    }
    if (types_.is_class(type_id)) {
      builder.CreateCall(class_drop(type_id), {value});
    }
  }

  // Retain the managed subtree stored at `addr`. A struct with a user destructor is left
  // bitwise: its copy hooks (S07 manual lifecycle) own the deep copy, so the compiler must
  // not invent a second one; its release side still runs the user destructor.
  void emit_retain_at(llvm::IRBuilder<>& builder, TypeId type_id, llvm::Value* addr) {
    if (aggregate_lifecycle(type_id)) {
      builder.CreateCall(aggregate_retain_fn(type_id), {addr});
      return;
    }
    if (!types_.needs_lifecycle(type_id)) return;
    llvm::Value* value = builder.CreateLoad(type(type_id), addr);
    if (types_.is_weak(type_id)) {
      builder.CreateCall(weak_retain_hook_, {value});
      return;
    }
    if (types_.is_delegate(type_id)) {
      builder.CreateCall(array_retain_hook_,
                         {builder.CreateExtractValue(value, {1})});
      return;
    }
    if (types_.is_interface_value(type_id)) {
      value = builder.CreateExtractValue(value, {0});
    }
    builder.CreateCall(retain_hook_, {value});
  }

  llvm::Function* aggregate_release_fn(TypeId id) {
    if (const auto found = aggregate_release_fn_.find(id.value());
        found != aggregate_release_fn_.end()) {
      return found->second;
    }
    return build_aggregate_fn(id, false, aggregate_release_fn_);
  }

  llvm::Function* aggregate_retain_fn(TypeId id) {
    if (const auto found = aggregate_retain_fn_.find(id.value());
        found != aggregate_retain_fn_.end()) {
      return found->second;
    }
    return build_aggregate_fn(id, true, aggregate_retain_fn_);
  }

  llvm::Function* build_aggregate_fn(TypeId id, bool retain,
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
        builder.CreateRetVoid();
        return function;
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
    // payload's managed slots are touched.
    llvm::Value* tag = builder.CreateLoad(i32, base);
    auto* exit_block = llvm::BasicBlock::Create(context_, "done", function);
    for (std::size_t alt = 0; alt < info.alternatives.size(); ++alt) {
      bool any = false;
      for (TypeId payload : info.alternatives[alt].payload) {
        if (types_.needs_lifecycle(payload)) any = true;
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
        if (!types_.needs_lifecycle(payload)) continue;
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

  llvm::Value* struct_field_address(llvm::IRBuilder<>& builder, TypeId id,
                                    llvm::Value* base, std::uint32_t index,
                                    [[maybe_unused]] bool object) {
    const std::uint64_t offset =
        types_.info(id).fields.at(index).offset;
    return builder.CreateGEP(llvm::Type::getInt8Ty(context_), base,
                             llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                                    offset));
  }

  llvm::Value* object_address(llvm::IRBuilder<>& builder, TypeId id, llvm::Value* base,
                              std::uint32_t index) {
    return struct_field_address(builder, id, base, index, true);
  }

  llvm::Type* object_type(TypeId id) {
    const TypeInfo& info = types_.info(id);
    std::vector<llvm::Type*> fields;
    fields.reserve(info.fields.size() + 1);
    fields.push_back(llvm::Type::getInt64Ty(context_));  // refcount
    for (const StructField& field : info.fields) fields.push_back(type(field.type));
    fields.push_back(llvm::Type::getInt64Ty(context_));  // active borrows
    llvm::StructType* struct_type = llvm::StructType::get(context_, fields);
    const std::uint64_t want = (info.object_bits + 7) / 8;
    const std::uint64_t have = module_->getDataLayout().getTypeAllocSize(struct_type);
    if (want > have) {
      fields.push_back(llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), want - have));
      struct_type = llvm::StructType::get(context_, fields);
    }
    return struct_type;
  }

  llvm::GlobalVariable* extern_global(InternedString name, TypeId type_id) {
    const std::string key = std::string(interner_.view(name));
    if (const auto found = extern_globals_.find(key); found != extern_globals_.end()) {
      return found->second;
    }
    // Exported variables are defined here; extern imports stay external.
    llvm::Constant* initializer = nullptr;
    for (const mir::MirDefinedGlobal& global : unit_.defined_globals) {
      if (interner_.view(global.name) == key) {
        llvm::Type* storage = type(global.type);
        using Kind = mir::MirGlobalInitializer::Kind;
        switch (global.initializer.kind) {
          case Kind::Integer:
          case Kind::Bool:
          case Kind::Char:
            initializer = llvm::ConstantInt::get(storage, global.initializer.bits);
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
          case Kind::None:
          default:
            initializer = llvm::Constant::getNullValue(storage);
            break;
        }
        break;
      }
    }
    auto* global = new llvm::GlobalVariable(
        *module_, type(type_id), false, llvm::GlobalValue::ExternalLinkage, initializer,
        key);
    extern_globals_[key] = global;
    return global;
  }

  llvm::Value* string_literal(std::string_view text) {
    return llvm::IRBuilder<>(context_).CreateGlobalString(text, ".muc.str", 0, module_.get());
  }

  [[nodiscard]] std::pair<std::string, int> source_location(Span span) const {
    if (!span.valid()) return {"<unknown>", 0};
    const LineColumn position = sources_.line_column(span);
    return {sources_.file(span.file).path, static_cast<int>(position.line)};
  }

  // Toolchain runtime hooks: they report the failure and terminate. Replacing terminate with
  // Mulan Error handling waits on the exception model.
  void create_runtime() {
    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    llvm::Type* void_type = llvm::Type::getVoidTy(context_);
    auto* printf_type =
        llvm::FunctionType::get(llvm::Type::getInt32Ty(context_),
                                {llvm::PointerType::getUnqual(context_)}, true);
    printf_ = module_->getOrInsertFunction("printf", printf_type);
    abort_ = module_->getOrInsertFunction(
        "abort", llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false));
    malloc_ = module_->getOrInsertFunction(
        "malloc", llvm::FunctionType::get(llvm::PointerType::getUnqual(context_),
                                          {llvm::Type::getInt64Ty(context_)}, false));
    calloc_ = module_->getOrInsertFunction(
        "calloc", llvm::FunctionType::get(llvm::PointerType::getUnqual(context_),
                                          {llvm::Type::getInt64Ty(context_),
                                           llvm::Type::getInt64Ty(context_)},
                                          false));
    free_ = module_->getOrInsertFunction(
        "free", llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                        {llvm::PointerType::getUnqual(context_)}, false));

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
      builder.CreateCall(free_, {pointer});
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
      builder.CreateCall(free_, {pointer});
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
      llvm::Value* rc = builder.CreateLoad(i64, array_retain_hook_->getArg(0));
      builder.CreateStore(
          builder.CreateAdd(rc, llvm::ConstantInt::get(i64, 1)),
          array_retain_hook_->getArg(0));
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
      llvm::Value* rc = builder.CreateLoad(i64, array_release_hook_->getArg(0));
      llvm::Value* next = builder.CreateSub(rc, llvm::ConstantInt::get(i64, 1));
      builder.CreateStore(next, array_release_hook_->getArg(0));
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
      builder.CreateCall(free_, {array_release_hook_->getArg(0)});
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
      llvm::Value* rc = builder.CreateLoad(i64, array_release_interface_hook_->getArg(0));
      llvm::Value* next = builder.CreateSub(rc, llvm::ConstantInt::get(i64, 1));
      builder.CreateStore(next, array_release_interface_hook_->getArg(0));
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
      llvm::Value* destroy_fn = builder.CreateLoad(
          llvm::PointerType::getUnqual(context_),
          builder.CreateGEP(llvm::PointerType::getUnqual(context_), itable,
                            llvm::ConstantInt::get(i64, 0)));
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
      builder.CreateCall(free_, {array_release_interface_hook_->getArg(0)});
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
      llvm::Value* rc =
          builder.CreateLoad(i64, array_release_struct_hook_->getArg(0));
      llvm::Value* next = builder.CreateSub(rc, llvm::ConstantInt::get(i64, 1));
      builder.CreateStore(next, array_release_struct_hook_->getArg(0));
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
      builder.CreateCall(free_, {array_release_struct_hook_->getArg(0)});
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
      llvm::Value* rc = builder.CreateLoad(i64, env_release_hook_->getArg(0));
      llvm::Value* next = builder.CreateSub(rc, llvm::ConstantInt::get(i64, 1));
      builder.CreateStore(next, env_release_hook_->getArg(0));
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
      builder.CreateCall(free_, {env_release_hook_->getArg(0)});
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
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
    }
  }

  void branch_on_failure(llvm::IRBuilder<>& builder, llvm::Value* condition,
                         BlockId fail_block) {
    llvm::BasicBlock* ok =
        llvm::BasicBlock::Create(context_, "check.ok", current_llvm_function_);
    builder.CreateCondBr(condition, current_blocks_->at(fail_block.value()), ok);
    builder.SetInsertPoint(ok);
  }

  void emit_guard(llvm::IRBuilder<>& builder, llvm::Value* condition, llvm::Function* hook,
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

  llvm::Function* env_drop(TypeId env_type) {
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
      if (types_.is_class(field_type)) {
        llvm::Value* handle = builder.CreateLoad(
            llvm::PointerType::getUnqual(context_), address);
        builder.CreateCall(env.fields[i].is_weak ? weak_release_hook_ : class_drop(field_type),
                           {handle});
      } else if (types_.is_delegate(field_type)) {
        llvm::Value* delegate_value = builder.CreateLoad(type(field_type), address);
        builder.CreateCall(
            env_release_hook_,
            {builder.CreateExtractValue(delegate_value, {1})});
      } else if (types_.kind(field_type) == TypeKind::Struct &&
                 unit_.destructors.contains(field_type.value())) {
        builder.CreateCall(
            llvm_functions_.at(
                unit_.destructors.at(field_type.value()).value()),
            {address});
      }
    }
    builder.CreateRetVoid();
    env_drops_[env_type.value()] = drop;
    return drop;
  }

  llvm::Function* delegate_thunk(FuncId id) {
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
    std::vector<llvm::Value*> args;
    for (std::size_t i = 1; i < params.size(); ++i) {
      args.push_back(thunk->getArg(static_cast<unsigned>(i)));
    }
    llvm::Value* result =
        builder.CreateCall(llvm_functions_.at(id.value()), args);
    if (types_.is_void(target.return_type)) {
      builder.CreateRetVoid();
    } else {
      builder.CreateRet(result);
    }
    delegate_thunks_[id.value()] = thunk;
    return thunk;
  }

  llvm::Value* operand(llvm::IRBuilder<>& builder, const mir::Operand& value) {
    return std::visit(
        [&](const auto& data) -> llvm::Value* {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::Place>) {
            return builder.CreateLoad(type(value.type), place_address(builder, data));
          } else if constexpr (std::is_same_v<T, mir::IntConstant>) {
            return llvm::ConstantInt::get(type(value.type), data.value);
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

  llvm::Value* rvalue(llvm::IRBuilder<>& builder, const mir::Rvalue& value) {
    return std::visit(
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

  llvm::Value* lower_unary(llvm::IRBuilder<>& builder, UnaryOp op, llvm::Value* value,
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

  llvm::Value* compare(llvm::IRBuilder<>& builder, BinaryOp op, llvm::Value* lhs,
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

  llvm::Value* lower_binary(llvm::IRBuilder<>& builder, BinaryOp op, llvm::Value* lhs,
                            llvm::Value* rhs, TypeId lhs_type, TypeId rhs_type) {
    if (op == BinaryOp::Subtract && types_.is_pointer(lhs_type) &&
        types_.is_pointer(rhs_type)) {
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Value* left = builder.CreatePtrToInt(lhs, i64);
      llvm::Value* right = builder.CreatePtrToInt(rhs, i64);
      const std::uint64_t element_bits = types_.info(types_.info(lhs_type).element).bits;
      const std::uint64_t element_size = element_bits == 0 ? 1 : (element_bits + 7) / 8;
      llvm::Value* bytes = builder.CreateSub(left, right);
      llvm::Value* count = builder.CreateSDiv(
          bytes, llvm::ConstantInt::get(i64, element_size));
      return builder.CreateIntCast(count, type(types_.isize_type()), true);
    }
    if ((op == BinaryOp::Add || op == BinaryOp::Subtract) && types_.is_pointer(lhs_type) &&
        types_.is_integer(rhs_type)) {
      const TypeId element = types_.info(lhs_type).element;
      llvm::Value* index = rhs;
      if (op == BinaryOp::Subtract) {
        llvm::Value* zero = llvm::ConstantInt::get(rhs->getType(), 0);
        index = builder.CreateSub(zero, rhs);
      }
      return builder.CreateInBoundsGEP(type(element), lhs, index);
    }
    if (op == BinaryOp::Add && types_.is_integer(lhs_type) && types_.is_pointer(rhs_type)) {
      const TypeId element = types_.info(rhs_type).element;
      return builder.CreateInBoundsGEP(type(element), rhs, lhs);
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

  llvm::Value* lower_cast(llvm::IRBuilder<>& builder, llvm::Value* value, TypeId from,
                          TypeId to) {
    if (from == to) return value;
    // Function pointers share the opaque pointer representation; a cast only changes the
    // signature the programmer promises to call through.
    if (types_.is_function_pointer(from) && types_.is_function_pointer(to)) return value;
    if (types_.is_null(from)) return value;  // the null constant is already a pointer
    if (types_.is_weak(to) && types_.is_class(from)) return value;  // same pointer
    if (types_.is_weak(from) && types_.is_class(to)) return value;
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
    const bool from_signed = is_signed(from) || types_.is_enum(from);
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

  void lower_stmt(llvm::IRBuilder<>& builder, const mir::Stmt& statement) {
    set_debug_location(builder, statement.span);
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            llvm::Value* value = rvalue(builder, data.rvalue);
            if (value != nullptr) {
              llvm::Value* address = place_address(builder, data.place);
              builder.CreateStore(value, address);
            }
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            llvm::Value* address = place_address(builder, data.place);
            builder.CreateStore(llvm::Constant::getNullValue(type(data.type)), address);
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
              add_failure(invalid);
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
                add_failure(builder.CreateICmpNE(restored, lhs));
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
            llvm::Value* too_low = builder.CreateFCmpOLT(
                value, llvm::ConstantFP::get(float_ty, lower));
            llvm::Value* too_high = builder.CreateFCmpOGE(
                value, llvm::ConstantFP::get(float_ty, upper));
            llvm::Value* failed = builder.CreateOr(
                invalid, builder.CreateOr(too_low, too_high));
            branch_on_failure(builder, failed, data.fail);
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
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* word =
                builder.CreateLoad(i64, borrow_word_address(builder, data.value.type, handle));
            builder.CreateStore(
                builder.CreateAdd(word, llvm::ConstantInt::get(i64, 1)),
                borrow_word_address(builder, data.value.type, handle));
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
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* word =
                builder.CreateLoad(i64, borrow_word_address(builder, data.value.type, handle));
            builder.CreateStore(
                builder.CreateSub(word, llvm::ConstantInt::get(i64, 1)),
                borrow_word_address(builder, data.value.type, handle));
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
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* word =
                builder.CreateLoad(i64, borrow_word_address(builder, data.value.type, handle));
            branch_on_failure(
                builder, builder.CreateICmpNE(word, llvm::ConstantInt::get(i64, 0)),
                data.fail);
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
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
            builder.CreateStore(
                llvm::ConstantPointerNull::get(
                    llvm::PointerType::getUnqual(context_)),
                exc_value_);
            builder.CreateStore(
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                       static_cast<std::uint64_t>(data.tag.value())),
                exc_tag_);
            builder.CreateStore(
                llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1),
                exc_pending_);
          } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
            const TypeId dynamic_type =
                current_function_->locals[data.destination.value()].type;
            llvm::Value* address = slot(data.destination);
            llvm::Value* data_value = operand(builder, data.value);
            std::vector<llvm::Constant*> methods;
            methods.reserve(data.methods.size() + 1);
            methods.push_back(class_drop(data.concrete));  // slot 0: drop
            for (FuncId method : data.methods) {
              methods.push_back(llvm_functions_.at(method.value()));
            }
            auto* array_type =
                llvm::ArrayType::get(llvm::PointerType::getUnqual(context_),
                                     methods.size());
            auto* table = new llvm::GlobalVariable(
                *module_, array_type, true, llvm::GlobalValue::InternalLinkage,
                llvm::ConstantArray::get(array_type, methods), ".vtable");
            // The dynamic value owns a reference to the object.
            builder.CreateCall(retain_hook_, {data_value});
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
            llvm::Value* tag = builder.CreateLoad(
                llvm::Type::getInt64Ty(context_),
                builder.CreateStructGEP(type(source_type), source_address, 2));
            llvm::Value* table =
                builder.CreateCall(iface_table(data.target_interface), {tag});
            builder.CreateCall(retain_hook_, {data_value});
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
            builder.CreateCondBr(match, ok, current_blocks_->at(data.fail.value()));
            builder.SetInsertPoint(ok);
            builder.CreateCall(retain_hook_, {data_value});
            const TypeId destination_type =
                current_function_->locals[data.destination.value()].type;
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
                                           data.slot + 1)));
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
            llvm::Value* result = builder.CreateCall(
                llvm::FunctionType::get(return_type, params, false), entry, args);
            if (data.has_destination) builder.CreateStore(result, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
            llvm::Value* pending =
                builder.CreateLoad(llvm::Type::getInt8Ty(context_), exc_pending_);
            builder.CreateStore(
                builder.CreateICmpNE(pending, llvm::ConstantInt::get(
                                                  llvm::Type::getInt8Ty(context_), 0)),
                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt>) {
            builder.CreateStore(
                llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_),
                                       data.pending ? 1 : 0),
                exc_pending_);
          } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
            llvm::Value* saved =
                builder.CreateLoad(llvm::Type::getInt8Ty(context_), slot(data.source));
            builder.CreateStore(saved, exc_pending_);
          } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
            builder.CreateStore(
                builder.CreateLoad(llvm::PointerType::getUnqual(context_), exc_value_),
                slot(data.value));
            builder.CreateStore(
                builder.CreateLoad(llvm::Type::getInt64Ty(context_), exc_tag_),
                slot(data.tag));
          } else if constexpr (std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
            builder.CreateStore(
                builder.CreateLoad(llvm::PointerType::getUnqual(context_),
                                   slot(data.value)),
                exc_value_);
            builder.CreateStore(
                builder.CreateLoad(llvm::Type::getInt64Ty(context_), slot(data.tag)),
                exc_tag_);
          } else if constexpr (std::is_same_v<T, mir::UncaughtCheckStmt>) {
            llvm::Value* pending =
                builder.CreateLoad(llvm::Type::getInt8Ty(context_), exc_pending_);
            llvm::Value* raised = builder.CreateICmpNE(
                pending, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0));
            llvm::BasicBlock* report =
                llvm::BasicBlock::Create(context_, "uncaught", current_llvm_function_);
            llvm::BasicBlock* done =
                llvm::BasicBlock::Create(context_, "uncaught.done",
                                         current_llvm_function_);
            builder.CreateCondBr(raised, report, done);
            builder.SetInsertPoint(report);
            builder.CreateCall(printf_, {string_literal("uncaught exception\n")});
            // abort() need not flush stdio. Preserve the diagnostic when stdout is a pipe.
            auto* ptr = llvm::PointerType::getUnqual(context_);
            auto flush = module_->getOrInsertFunction(
                "fflush", llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {ptr}, false));
            builder.CreateCall(flush, {llvm::ConstantPointerNull::get(ptr)});
            builder.CreateCall(abort_);
            builder.CreateUnreachable();
            builder.SetInsertPoint(done);
          } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            if (!data.rethrow) {
              llvm::Value* value = operand(builder, data.value);
              builder.CreateCall(retain_hook_, {value});
              builder.CreateStore(value, exc_value_);
              builder.CreateStore(
                  llvm::ConstantInt::get(i64,
                                         static_cast<std::uint64_t>(data.tag.value())),
                  exc_tag_);
            } else {
              // The runtime takes a fresh reference for the propagated exception; the catch
              // binding releases its own reference when the handler unwinds.
              if (data.raw_value.valid()) {
                llvm::Value* value = builder.CreateLoad(
                    llvm::PointerType::getUnqual(context_), slot(data.raw_value));
                builder.CreateCall(retain_hook_, {value});
                builder.CreateStore(value, exc_value_);
                llvm::Value* tag = builder.CreateLoad(
                    llvm::Type::getInt64Ty(context_), slot(data.tag_local));
                builder.CreateStore(tag, exc_tag_);
              } else {
                llvm::Value* value = builder.CreateLoad(
                    llvm::PointerType::getUnqual(context_), exc_value_);
                builder.CreateCall(retain_hook_, {value});
              }
            }
            builder.CreateStore(
                llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1),
                exc_pending_);
          } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt>) {
            llvm::Value* tag = builder.CreateLoad(llvm::Type::getInt64Ty(context_),
                                                   exc_tag_);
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
            llvm::Value* value = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_), exc_value_);
            if (data.dynamic_binding) {
              llvm::Value* tag = builder.CreateLoad(
                  llvm::Type::getInt64Ty(context_), exc_tag_);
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
              llvm::Value* tag = builder.CreateLoad(
                  llvm::Type::getInt64Ty(context_), exc_tag_);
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
          } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* handle = operand(builder, data.value);
            llvm::Value* length = builder.CreateLoad(
                i64, builder.CreateGEP(llvm::Type::getInt8Ty(context_), handle,
                                       llvm::ConstantInt::get(i64, 8)));
            builder.CreateStore(length, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
            // Header: { rc@0, outer length@8, active borrows@16 }, then the element data.
            const std::uint64_t data_offset = 24;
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
            llvm::Value* block = builder.CreateCall(
                calloc_, {llvm::ConstantInt::get(i64, 1), bytes});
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
                i8, handle, llvm::ConstantInt::get(i64, 24));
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
            llvm::Value* env = builder.CreateCall(
                calloc_,
                {llvm::ConstantInt::get(i64, 1),
                 llvm::ConstantInt::get(
                     i64, (types_.info(data.env_type).bits + 7) / 8)});
            builder.CreateStore(llvm::ConstantInt::get(i64, 1), env);
            builder.CreateStore(
                env_drop(data.env_type),
                builder.CreateStructGEP(type(data.env_type), env, 1));
            const TypeInfo& env_info = types_.info(data.env_type);
            for (std::size_t i = 0; i < data.captures.size(); ++i) {
              llvm::Value* capture = operand(builder, data.captures[i]);
              const TypeId capture_type = env_info.fields[i + 2].type;
              const bool weak_capture = env_info.fields[i + 2].is_weak;
              if (types_.is_class(capture_type)) {
                builder.CreateCall(weak_capture ? weak_retain_hook_ : retain_hook_,
                                   {capture});
              } else if (types_.is_delegate(capture_type)) {
                builder.CreateCall(
                    array_retain_hook_,
                    {builder.CreateExtractValue(capture, {1})});
              }
              builder.CreateStore(
                  capture,
                  builder.CreateStructGEP(type(data.env_type), env,
                                          static_cast<unsigned>(i + 2)));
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
              sret_slot = entry_alloca(builder, type(signature.element));
              args.push_back(sret_slot);
              params.push_back(llvm::PointerType::getUnqual(context_));
            }
            std::vector<TypeId> arg_types;
            arg_types.reserve(data.args.size());
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              const TypeId arg_type =
                  i < signature.fields.size() ? signature.fields[i].type
                                              : data.args[i].type;
              arg_types.push_back(arg_type);
              llvm::Value* value = operand(builder, data.args[i]);
              const CAggregate coercion =
                  c_abi ? c_aggregate(arg_type) : CAggregate::None;
              llvm::Type* param_type = type(arg_type);
              if (is_value_coercion(coercion)) {
                llvm::Value* temp = entry_alloca(builder, value->getType());
                builder.CreateStore(value, temp);
                param_type = coerce_type(arg_type);
                value = builder.CreateLoad(
                    param_type,
                    builder.CreateBitCast(
                        temp, llvm::PointerType::get(context_, 0)));
              } else if (coercion == CAggregate::ByRef) {
                llvm::Value* temp = entry_alloca(builder, value->getType());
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
            llvm::CallInst* result = builder.CreateCall(
                llvm::FunctionType::get(return_type, params, false), callee, args);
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
          } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
            llvm::Value* raw = builder.CreateCall(
                calloc_, {llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1),
                          llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                                 data.bytes)});
            // The object header stores the packed [strong:u32|weak:u32] reference counts.
            builder.CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1),
                                raw);
            builder.CreateStore(raw, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
            // A constructor that threw leaves no constructed object: only the storage goes.
            builder.CreateCall(free_, {operand(builder, data.value)});
          } else {
            const mir::MirFunction& callee = unit_.functions.at(data.callee.value());
            const bool c_abi = callee.is_extern || callee.is_export;
            const CAggregate return_coercion =
                c_abi ? c_aggregate(callee.return_type) : CAggregate::None;
            llvm::Value* sret_slot = nullptr;
            std::vector<llvm::Value*> args;
            args.reserve(data.args.size() + 1);
            if (return_coercion == CAggregate::ByRef) {
              sret_slot = entry_alloca(builder, type(callee.return_type));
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
                llvm::Value* temp = entry_alloca(builder, value->getType());
                builder.CreateStore(value, temp);
                value = builder.CreateLoad(
                    coerce_type(arg.type),
                    builder.CreateBitCast(
                        temp, llvm::PointerType::get(context_, 0)));
              } else if (coercion == CAggregate::ByRef) {
                llvm::Value* temp = entry_alloca(builder, value->getType());
                builder.CreateStore(value, temp);
                value = temp;
              }
              args.push_back(value);
            }
            llvm::CallInst* call =
                builder.CreateCall(llvm_functions_.at(data.callee.value()), args);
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

  void lower_terminator(llvm::IRBuilder<>& builder, const mir::Terminator& terminator) {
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
                  (fn.is_extern || fn.is_export) ? c_aggregate(fn.return_type)
                                                 : CAggregate::None;
              if (is_value_coercion(coercion)) {
                llvm::Value* temp = entry_alloca(builder, value->getType());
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

  // Win64 C ABI coercion for by-value aggregates (S17.1.R03/S17.2.R01): clang performs this
  // in its frontend because LLVM's backend lowers raw aggregate IR element-wise (an 8-byte
  // struct would go into two i32 registers instead of one). Sizes up to 8 bytes pass as an
  // integer of the same size; larger values pass by reference (byval / sret).
  enum class CAggregate : std::uint8_t {
    None,
    Int,
    IntPair,
    Sse,
    SsePair,
    IntSse,
    SseInt,
    Hfa,
    ByRef,
  };

  static constexpr bool is_value_coercion(CAggregate coercion) {
    return coercion != CAggregate::None && coercion != CAggregate::ByRef;
  }

  [[nodiscard]] bool c_abi_windows() const {
    return target_.os == Os::Windows && target_.arch == Arch::X86_64;
  }

  [[nodiscard]] static std::uint64_t bytes_of(const TypeInfo& info) {
    return (info.bits + 7) / 8;
  }

  enum class SysvClass : std::uint8_t { None, Integer, Sse };

  static void merge_sysv(SysvClass& destination, SysvClass source) {
    if (source == SysvClass::None) return;
    if (destination == SysvClass::None) {
      destination = source;
      return;
    }
    if (destination == SysvClass::Integer || source == SysvClass::Integer) {
      destination = SysvClass::Integer;
    }
  }

  void mark_sysv(std::uint64_t offset, std::uint64_t size, SysvClass cls,
                 std::array<SysvClass, 2>& chunks, bool& memory) const {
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

  void classify_sysv(TypeId id, std::uint64_t base, std::array<SysvClass, 2>& chunks,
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

  [[nodiscard]] CAggregate sysv_aggregate(TypeId id) const {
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

  [[nodiscard]] llvm::Type* sysv_coerce_type(TypeId id) {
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

  bool collect_hfa(TypeId id, std::vector<TypeId>& leaves) const {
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

  [[nodiscard]] bool aapcs_hfa(TypeId id, std::uint32_t& count) const {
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

  [[nodiscard]] llvm::Type* hfa_type(TypeId id) {
    std::vector<TypeId> leaves;
    collect_hfa(id, leaves);
    if (leaves.empty()) return type(id);
    if (leaves.size() == 1) return type(leaves.front());
    std::vector<llvm::Type*> fields;
    fields.reserve(leaves.size());
    for (TypeId leaf : leaves) fields.push_back(type(leaf));
    return llvm::StructType::get(context_, fields);
  }

  [[nodiscard]] CAggregate aapcs_aggregate(TypeId id) const {
    std::uint32_t hfa_count = 0;
    if (aapcs_hfa(id, hfa_count)) return CAggregate::Hfa;
    const std::uint64_t bytes = bytes_of(types_.info(id));
    if (bytes == 0) return CAggregate::None;
    if (bytes > 16) return CAggregate::ByRef;
    return bytes <= 8 ? CAggregate::Int : CAggregate::IntPair;
  }

  [[nodiscard]] CAggregate c_aggregate(TypeId type_id) const {
    const TypeKind kind = types_.kind(type_id);
    if (kind != TypeKind::Struct && kind != TypeKind::Union &&
        kind != TypeKind::Array) {
      return CAggregate::None;
    }
    if (c_abi_windows()) {
      const std::uint64_t bytes = bytes_of(types_.info(type_id));
      return bytes <= 8 ? CAggregate::Int : CAggregate::ByRef;
    }
    if (target_.os == Os::Windows) return CAggregate::None;
    if (target_.arch == Arch::X86_64) return sysv_aggregate(type_id);
    if (target_.arch == Arch::AArch64) return aapcs_aggregate(type_id);
    return CAggregate::None;
  }

  [[nodiscard]] llvm::Type* coerce_int_type(TypeId type_id) {
    return llvm::Type::getIntNTy(
        context_, static_cast<unsigned>(bytes_of(types_.info(type_id)) * 8));
  }

  [[nodiscard]] llvm::Type* coerce_type(TypeId type_id) {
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

  // ABI-lowering attributes must be present on the call as well as the declaration:
  // sret selects the hidden-return register (x8 on AAPCS64), and byval copies a
  // memory-class aggregate onto the callee's stack slot.
  void add_c_abi_call_attrs(llvm::CallInst* call, TypeId return_type,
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

  llvm::AllocaInst* entry_alloca(llvm::IRBuilder<>& builder, llvm::Type* ty) {
    llvm::AllocaInst* slot = builder.CreateAlloca(ty);
    llvm::BasicBlock& entry_block = builder.GetInsertBlock()->getParent()->getEntryBlock();
    slot->removeFromParent();
    slot->insertInto(&entry_block, entry_block.getFirstInsertionPt());
    return slot;
  }

  llvm::Value* promote_vararg(llvm::IRBuilder<>& builder, llvm::Value* value, TypeId type_id) {
    if (types_.is_float(type_id) && types_.info(type_id).bits == 32) {
      return builder.CreateFPExt(value, llvm::Type::getDoubleTy(context_));
    }
    // C default argument promotions: _Bool widens to int (0/1).
    if (types_.is_bool(type_id)) {
      return builder.CreateZExt(value, llvm::Type::getInt32Ty(context_));
    }
    if (types_.is_integer(type_id) && types_.info(type_id).bits < 32) {
      llvm::Type* target = llvm::Type::getInt32Ty(context_);
      return types_.is_signed_integer(type_id) ? builder.CreateSExt(value, target)
                                               : builder.CreateZExt(value, target);
    }
    return value;
  }

  std::pair<llvm::Value*, llvm::Value*> load_rc_counts(llvm::IRBuilder<>& builder,
                                                       llvm::Value* pointer) {
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
    llvm::Value* word = builder.CreateLoad(i64, pointer);
    llvm::Value* strong = builder.CreateTrunc(word, i32);
    llvm::Value* weak = builder.CreateTrunc(
        builder.CreateLShr(word, llvm::ConstantInt::get(i64, 32)), i32);
    return {strong, weak};
  }

  // Low 32 bits are the strong count; high 32 bits are the weak count.
  llvm::Value* pack_rc_counts(llvm::IRBuilder<>& builder, llvm::Value* strong,
                              llvm::Value* weak) {
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Value* strong64 = builder.CreateZExt(strong, i64);
    llvm::Value* weak64 =
        builder.CreateShl(builder.CreateZExt(weak, i64), llvm::ConstantInt::get(i64, 32));
    return builder.CreateOr(strong64, weak64);
  }

  llvm::BasicBlock* block_at(BlockId id) { return current_blocks_->at(id.value()); }

  std::unique_ptr<llvm::DIBuilder> di_builder_;
  std::unique_ptr<DebugInfoBuilder> debug_info_builder_;
  llvm::DICompileUnit* di_compile_unit_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::DIFile*> di_files_;
  std::unordered_map<std::uint32_t, llvm::DISubprogram*> di_subprograms_;
  llvm::DISubprogram* current_di_subprogram_ = nullptr;

  const mir::MirUnit& unit_;
  const TypeTable& types_;
  const TargetInfo& target_;
  const StringInterner& interner_;
  const SourceManager& sources_;
  llvm::LLVMContext context_;
  std::unique_ptr<llvm::Module> module_;
  std::unique_ptr<llvm::TargetMachine> machine_;
  std::string llvm_layout_;
  OptLevel opt_ = OptLevel::O0;
  bool debug_info_ = false;
  bool mingw_windows_ = false;
  std::string error_;
  std::vector<llvm::Function*> llvm_functions_;
  const mir::MirFunction* current_function_ = nullptr;
  llvm::FunctionCallee printf_;
  llvm::FunctionCallee abort_;
  llvm::FunctionCallee malloc_;
  llvm::FunctionCallee calloc_;
  llvm::FunctionCallee free_;
  llvm::GlobalVariable* exc_value_ = nullptr;
  llvm::GlobalVariable* exc_tag_ = nullptr;
  llvm::GlobalVariable* exc_pending_ = nullptr;
  llvm::Function* retain_hook_ = nullptr;
  llvm::Function* release_hook_ = nullptr;
  llvm::Function* weak_retain_hook_ = nullptr;
  llvm::Function* weak_release_hook_ = nullptr;
  llvm::Function* weak_upgrade_hook_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::Function*> drop_functions_;
  std::unordered_map<std::uint32_t, llvm::Function*> aggregate_release_fn_;
  std::unordered_map<std::uint32_t, llvm::Function*> aggregate_retain_fn_;
  std::unordered_map<std::uint64_t, llvm::GlobalVariable*> iface_tables_;
  std::unordered_map<std::uint32_t, llvm::Function*> iface_lookup_;
  std::unordered_map<std::string, llvm::GlobalVariable*> extern_globals_;
  llvm::Function* copy_hook_ = nullptr;
  llvm::Function* array_retain_hook_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::Function*> delegate_thunks_;
  std::unordered_map<std::uint32_t, llvm::Function*> env_drops_;
  llvm::Function* env_release_hook_ = nullptr;
  llvm::Function* array_release_hook_ = nullptr;
  llvm::Function* array_release_struct_hook_ = nullptr;
  llvm::Function* array_release_interface_hook_ = nullptr;
  llvm::Function* bounds_hook_ = nullptr;
  llvm::Function* null_hook_ = nullptr;
  llvm::Function* current_llvm_function_ = nullptr;
  const std::vector<llvm::AllocaInst*>* current_slots_ = nullptr;
  llvm::Value* current_sret_ = nullptr;
  const std::vector<llvm::BasicBlock*>* current_blocks_ = nullptr;
};

}  // namespace

CodegenResult codegen_llvm(const mir::MirUnit& unit, const TypeTable& types,
                           const TargetInfo& target, const StringInterner& interner,
                           const SourceManager& sources,
                           const std::filesystem::path& object_path, OptLevel opt,
                           bool debug_info, bool mingw_windows) {
  CodegenResult result;
  Generator generator(unit, types, target, interner, sources, opt, debug_info, mingw_windows);
  if (!generator.build()) {
    result.error = generator.error();
    result.llvm_data_layout = generator.llvm_layout();
    return result;
  }
  if (!object_path.empty() && !generator.write_object(object_path)) {
    result.error = generator.error();
    result.llvm_data_layout = generator.llvm_layout();
    return result;
  }
  result.ir = generator.ir();
  result.llvm_data_layout = generator.llvm_layout();
  result.ok = true;
  return result;
}

}  // namespace muc
