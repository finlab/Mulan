// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      DWARF types, subroutine signatures, and variable DIEs
// not:       see codegen/debug_info.hpp
// pass:      codegen
// concept:   debug information

#include "codegen/debug_info.hpp"

#include <string_view>

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/Instructions.h>

#include "base/string_interner.hpp"
#include "mir/mir.hpp"

namespace muc {

llvm::DIType* DebugInfoBuilder::di_type(TypeId id) {
  if (!types_.valid(id)) return nullptr;
  id = types_.unqualified(id);
  if (const auto found = cache_.find(id.value()); found != cache_.end()) {
    return found->second;
  }
  const TypeInfo& info = types_.info(id);
  const std::string_view raw_name = types_.name(id);
  const llvm::StringRef name(raw_name.data(), raw_name.size());
  llvm::DIType* result = nullptr;
  switch (info.kind) {
    case TypeKind::Error:
    case TypeKind::Void:
    case TypeKind::Null:
    case TypeKind::Self:
    case TypeKind::Const: result = nullptr; break;
    case TypeKind::Bool:
      result = builder_.createBasicType(name, info.bits, llvm::dwarf::DW_ATE_boolean);
      break;
    case TypeKind::Byte:
      result = builder_.createBasicType(name, info.bits, llvm::dwarf::DW_ATE_unsigned_char);
      break;
    case TypeKind::Char:
      result = builder_.createBasicType(
          name, info.bits, types_.is_signed_integer(id) ? llvm::dwarf::DW_ATE_signed_char
                                                        : llvm::dwarf::DW_ATE_unsigned_char);
      break;
    case TypeKind::Short:
    case TypeKind::Int:
    case TypeKind::Long:
    case TypeKind::ISize:
      result = builder_.createBasicType(name, info.bits, llvm::dwarf::DW_ATE_signed);
      break;
    case TypeKind::UShort:
    case TypeKind::UInt:
    case TypeKind::ULong:
    case TypeKind::USize:
      result = builder_.createBasicType(name, info.bits, llvm::dwarf::DW_ATE_unsigned);
      break;
    case TypeKind::Float:
    case TypeKind::Double:
      result = builder_.createBasicType(name, info.bits, llvm::dwarf::DW_ATE_float);
      break;
    case TypeKind::Pointer: {
      llvm::DIType* element = di_type(info.element);
      result = builder_.createPointerType(element, info.bits,
                                          static_cast<std::uint32_t>(info.align * 8));
      break;
    }
    case TypeKind::Class:
    case TypeKind::Weak:
    case TypeKind::DynamicArray:
    case TypeKind::FunctionPointer: {
      // The value is pointer-represented; the pointee/object layout is deferred.
      llvm::DIType* opaque = builder_.createUnspecifiedType(name);
      result = builder_.createPointerType(opaque, info.bits,
                                          static_cast<std::uint32_t>(info.align * 8));
      break;
    }
    case TypeKind::Array:
    case TypeKind::Struct:
    case TypeKind::Enum:
    case TypeKind::Union:
    case TypeKind::Variant:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::Delegate:
      // Composite layouts are a later increment; the name-only fallback stays truthful.
      result = builder_.createUnspecifiedType(name);
      break;
  }
  cache_.emplace(id.value(), result);
  return result;
}

llvm::DISubroutineType* DebugInfoBuilder::signature(const mir::MirFunction& function) {
  std::vector<llvm::Metadata*> elements;
  elements.reserve(function.params.size() + 1);
  elements.push_back(di_type(function.return_type));
  for (const MirLocalId param : function.params) {
    elements.push_back(di_type(function.locals.at(param.value()).type));
  }
  if (function.is_variadic) elements.push_back(builder_.createUnspecifiedParameter());
  return builder_.createSubroutineType(builder_.getOrCreateTypeArray(elements));
}

void DebugInfoBuilder::emit_variables(const mir::MirFunction& function,
                                      const StringInterner& interner,
                                      const std::vector<llvm::AllocaInst*>& slots,
                                      llvm::DISubprogram* subprogram, llvm::DIFile* file,
                                      llvm::BasicBlock* entry, unsigned line,
                                      unsigned column) {
  if (subprogram == nullptr || file == nullptr || entry == nullptr) return;
  if (slots.size() != function.locals.size()) return;
  llvm::DIExpression* expression = builder_.createExpression();
  llvm::DILocation* location =
      llvm::DILocation::get(context_, line, column, subprogram);
  const auto is_named = [&](const mir::MirLocal& local) {
    return !local.is_temp && local.name.valid() && !local.is_trusted;
  };

  for (std::size_t index = 0; index < function.params.size(); ++index) {
    const std::size_t local_index = function.params[index].value();
    const mir::MirLocal& local = function.locals.at(local_index);
    if (!is_named(local)) continue;
    llvm::DIType* type = di_type(local.type);
    if (type == nullptr) continue;
    const std::string_view raw_name = interner.view(local.name);
    const llvm::StringRef name(raw_name.data(), raw_name.size());
    const llvm::DINode::DIFlags flags =
        local.is_receiver ? llvm::DINode::FlagArtificial : llvm::DINode::FlagZero;
    llvm::DILocalVariable* variable = builder_.createParameterVariable(
        subprogram, name, static_cast<unsigned>(index + 1), file, line, type,
        /*AlwaysPreserve=*/false, flags);
    builder_.insertDeclare(slots.at(local_index), variable, expression, location, entry);
  }

  for (std::size_t index = 0; index < function.locals.size(); ++index) {
    const mir::MirLocal& local = function.locals[index];
    if (local.is_param || !is_named(local)) continue;
    llvm::DIType* type = di_type(local.type);
    if (type == nullptr) continue;
    const std::string_view raw_name = interner.view(local.name);
    const llvm::StringRef name(raw_name.data(), raw_name.size());
    llvm::DILocalVariable* variable = builder_.createAutoVariable(
        subprogram, name, file, line, type, /*AlwaysPreserve=*/false);
    builder_.insertDeclare(slots.at(index), variable, expression, location, entry);
  }
}

}  // namespace muc