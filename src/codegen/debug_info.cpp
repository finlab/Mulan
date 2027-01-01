// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      DWARF types, subroutine signatures, and variable DIEs
// not:       see codegen/debug_info.hpp
// pass:      codegen
// concept:   debug information

#include "codegen/debug_info.hpp"

#include <algorithm>
#include <limits>
#include <string_view>

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/Instructions.h>

#include "base/string_interner.hpp"
#include "mir/mir.hpp"
#include "source/source_manager.hpp"

namespace muc {

namespace {

// Anonymous unions are synthesized with `$anon$N` fields and `T.$anon` type names. DWARF
// models them the C way: an unnamed union-type member whose own type is unnamed, so
// debuggers promote its members into the enclosing aggregate.
[[nodiscard]] bool anonymous_union_type_name(llvm::StringRef name) {
  return name.starts_with("$anon$") || name.contains(".$anon");
}

[[nodiscard]] bool anonymous_union_field_name(const std::string& name) {
  return name.rfind("$anon$", 0) == 0;
}

}  // namespace

std::uint32_t debug_scope_for_span(const mir::MirFunction& function, Span span) {
  if (!span.valid()) return 0;
  std::uint32_t best = 0;
  std::uint32_t best_length = std::numeric_limits<std::uint32_t>::max();
  for (std::size_t i = 1; i < function.scopes.size(); ++i) {
    const Span& scope = function.scopes[i].span;
    if (!scope.valid() || scope.file != span.file) continue;
    if (scope.begin <= span.begin && span.end <= scope.end) {
      const std::uint32_t length = scope.end - scope.begin;
      if (length < best_length) {
        best_length = length;
        best = static_cast<std::uint32_t>(i);
      }
    }
  }
  return best;
}

llvm::DIType* DebugInfoBuilder::di_type(TypeId id) {
  if (!types_.valid(id)) return nullptr;
  if (const auto found = cache_.find(id.value()); found != cache_.end()) {
    return found->second;
  }
  if (types_.is_const(id)) {
    llvm::DIType* base = di_type(types_.unqualified(id));
    if (base == nullptr) return nullptr;
    llvm::DIType* qualified =
        builder_.createQualifiedType(llvm::dwarf::DW_TAG_const_type, base);
    cache_[id.value()] = qualified;
    return qualified;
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
    case TypeKind::Const:
    case TypeKind::Inference: result = nullptr; break;
    case TypeKind::TypeInfo:
      result = builder_.createBasicType(name, info.bits, llvm::dwarf::DW_ATE_unsigned);
      break;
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
    case TypeKind::Class: {
      llvm::DIType* object = di_class_object(id, name, info);
      if (object == nullptr) object = builder_.createUnspecifiedType(name);
      result = builder_.createPointerType(object, info.bits,
                                          static_cast<std::uint32_t>(info.align * 8));
      break;
    }
    case TypeKind::Weak: {
      llvm::DIType* pointee = nullptr;
      if (types_.valid(info.element)) {
        const TypeId element = types_.unqualified(info.element);
        if (types_.valid(element) && types_.kind(element) == TypeKind::Class) {
          pointee = di_class_object(element, types_.name(element), types_.info(element));
        }
      }
      if (pointee == nullptr) pointee = builder_.createUnspecifiedType(name);
      result = builder_.createPointerType(pointee, info.bits,
                                          static_cast<std::uint32_t>(info.align * 8));
      break;
    }
    case TypeKind::DynamicArray: {
      // T[] is a handle to an RC block { rc@0, len@8, data@aligned offset } (S02.2.R02).
      result = builder_.createPointerType(di_array_header(name, info), info.bits,
                                          static_cast<std::uint32_t>(info.align * 8));
      break;
    }
    case TypeKind::FunctionPointer: {
      // The value is one code pointer; describe the pointee signature so a debugger
      // shows the parameters and the return type.
      std::vector<llvm::Metadata*> signature;
      signature.reserve(info.fields.size() + 1);
      signature.push_back(di_type(info.element));
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        const StructField& parameter = info.fields[i];
        const CallableParamMode mode =
            i < info.param_modes.size() ? info.param_modes[i]
                                        : CallableParamMode::Value;
        signature.push_back(di_type(mode == CallableParamMode::Value
                                        ? parameter.type
                                        : types_.pointer_to(parameter.type)));
      }
      llvm::DISubroutineType* subroutine =
          builder_.createSubroutineType(builder_.getOrCreateTypeArray(signature));
      result = builder_.createPointerType(subroutine, info.bits,
                                          static_cast<std::uint32_t>(info.align * 8));
      break;
    }
    case TypeKind::Delegate:
      result = di_handle_struct(id, name, info, {"code", "env"});
      break;
    case TypeKind::DynamicInterface:
      result = di_handle_struct(id, name, info, {"data", "itable", "tag"});
      break;
    case TypeKind::Struct: result = di_aggregate(id, name, info, /*is_union=*/false); break;
    case TypeKind::Union: result = di_aggregate(id, name, info, /*is_union=*/true); break;
    case TypeKind::Array: {
      llvm::DIType* element = di_type(info.element);
      if (element == nullptr) element = builder_.createUnspecifiedType(name);
      std::vector<llvm::Metadata*> subscripts;
      subscripts.push_back(
          builder_.getOrCreateSubrange(0, static_cast<std::int64_t>(info.length)));
      result = builder_.createArrayType(
          info.bits, static_cast<std::uint32_t>(info.align * 8), element,
          builder_.getOrCreateArray(subscripts));
      break;
    }
    case TypeKind::Enum: {
      const bool is_unsigned = !types_.is_signed_enum(id);
      std::vector<llvm::Metadata*> elements;
      elements.reserve(info.variants.size());
      for (const EnumVariant& variant : info.variants) {
        elements.push_back(builder_.createEnumerator(
            variant.name, variant.value, /*IsUnsigned=*/is_unsigned));
      }
      // Attribute the enum to its declaring file, not to the compilation unit's first file.
      llvm::DIFile* enum_file = file_;
      if (info.decl_span.valid() && file_for_) {
        if (llvm::DIFile* declared = file_for_(info.decl_span)) enum_file = declared;
      }
      result = builder_.createEnumerationType(
          scope_, name, enum_file, 0, info.bits, static_cast<std::uint32_t>(info.align * 8),
          builder_.getOrCreateArray(elements), di_type(types_.enum_underlying(id)), 0, name);
      break;
    }
    case TypeKind::Variant: result = di_variant(id, name, info); break;
    case TypeKind::Interface:
      result = builder_.createUnspecifiedType(name);
      break;
  }
  cache_.emplace(id.value(), result);
  return result;
}

llvm::DIType* DebugInfoBuilder::forward_decl(TypeId id, llvm::StringRef name,
                                             bool is_union) {
  if (const auto found = forwards_.find(id.value()); found != forwards_.end()) {
    return found->second;
  }
  const bool anonymous = anonymous_union_type_name(name);
  const llvm::StringRef display = anonymous ? llvm::StringRef{} : name;
  const llvm::StringRef identifier = anonymous ? llvm::StringRef{} : name;
  llvm::DIType* result = builder_.createForwardDecl(
      is_union ? llvm::dwarf::DW_TAG_union_type : llvm::dwarf::DW_TAG_structure_type, display,
      scope_, file_, 0, 0, 0, 0, identifier);
  forwards_[id.value()] = result;
  return result;
}

llvm::DIType* DebugInfoBuilder::di_aggregate(TypeId id, llvm::StringRef name,
                                             const TypeInfo& info, bool is_union) {
  if (file_ == nullptr || scope_ == nullptr) return builder_.createUnspecifiedType(name);
  if (building_.contains(id.value())) return forward_decl(id, name, is_union);
  building_.insert(id.value());
  const bool anonymous = anonymous_union_type_name(name);
  const llvm::StringRef display = anonymous ? llvm::StringRef{} : name;
  const llvm::StringRef identifier = anonymous ? llvm::StringRef{} : name;
  std::vector<llvm::Metadata*> elements;
  elements.reserve(info.fields.size());
  for (const StructField& field : info.fields) {
    llvm::DIType* field_type = di_type(field.type);
    if (field_type == nullptr) continue;
    const TypeInfo& field_info = types_.info(field.type);
    const llvm::StringRef member_name =
        anonymous_union_field_name(field.name) ? llvm::StringRef{} : llvm::StringRef(field.name);
    elements.push_back(builder_.createMemberType(
        scope_, member_name, file_, 0, field_info.bits,
        static_cast<std::uint32_t>(field_info.align * 8),
        static_cast<std::uint64_t>(field.offset) * 8, llvm::DINode::FlagZero, field_type));
  }
  const llvm::DINodeArray members = builder_.getOrCreateArray(elements);
  const std::uint32_t align =
      static_cast<std::uint32_t>((info.align == 0 ? 1 : info.align) * 8);
  llvm::DIType* result =
      is_union ? builder_.createUnionType(scope_, display, file_, 0, info.bits, align,
                                          llvm::DINode::FlagZero, members, 0, identifier)
               : builder_.createStructType(
                     scope_, display, file_, 0, info.bits, align, llvm::DINode::FlagZero,
                     nullptr, members, 0, nullptr, identifier);
  building_.erase(id.value());
  cache_[id.value()] = result;
  return result;
}

llvm::DIType* DebugInfoBuilder::di_class_object(TypeId id, llvm::StringRef name,
                                                const TypeInfo& info) {
  if (file_ == nullptr || scope_ == nullptr) return nullptr;
  if (const auto found = objects_.find(id.value()); found != objects_.end()) {
    return found->second;
  }
  if (building_.contains(id.value())) return forward_decl(id, name, false);
  building_.insert(id.value());
  std::vector<llvm::Metadata*> elements;
  elements.reserve(info.fields.size());
  for (const StructField& field : info.fields) {
    llvm::DIType* field_type = di_type(field.type);
    if (field_type == nullptr) continue;
    const TypeInfo& field_info = types_.info(field.type);
    elements.push_back(builder_.createMemberType(
        scope_, field.name, file_, 0, field_info.bits,
        static_cast<std::uint32_t>(field_info.align * 8),
        static_cast<std::uint64_t>(field.offset) * 8, llvm::DINode::FlagZero, field_type));
  }
  const std::uint32_t align = static_cast<std::uint32_t>(
      (info.object_align == 0 ? 1 : info.object_align) * 8);
  llvm::DIType* object = builder_.createStructType(
      scope_, name, file_, 0, info.object_bits, align, llvm::DINode::FlagZero, nullptr,
      builder_.getOrCreateArray(elements), 0, nullptr, name);
  building_.erase(id.value());
  objects_[id.value()] = object;
  return object;
}

llvm::DIType* DebugInfoBuilder::di_handle_struct(
    TypeId id, llvm::StringRef name, const TypeInfo& info,
    std::initializer_list<llvm::StringRef> members) {
  if (file_ == nullptr || scope_ == nullptr || members.size() == 0) {
    return builder_.createUnspecifiedType(name);
  }
  const std::uint64_t pointer_bits =
      info.bits / static_cast<std::uint64_t>(members.size());
  const std::uint32_t pointer_align =
      static_cast<std::uint32_t>((info.align == 0 ? 1 : info.align) * 8);
  std::vector<llvm::Metadata*> elements;
  elements.reserve(members.size());
  std::size_t index = 0;
  for (const llvm::StringRef member : members) {
    llvm::DIType* pointer =
        builder_.createPointerType(nullptr, pointer_bits, pointer_align);
    elements.push_back(builder_.createMemberType(
        scope_, member, file_, 0, pointer_bits, pointer_align,
        static_cast<std::uint64_t>(index) * pointer_bits, llvm::DINode::FlagZero, pointer));
    ++index;
  }
  llvm::DIType* result = builder_.createStructType(
      scope_, name, file_, 0, info.bits, pointer_align, llvm::DINode::FlagZero, nullptr,
      builder_.getOrCreateArray(elements), 0, nullptr, name);
  cache_[id.value()] = result;
  return result;
}

llvm::DIType* DebugInfoBuilder::di_array_header(llvm::StringRef name, const TypeInfo& info) {
  if (file_ == nullptr || scope_ == nullptr) return builder_.createUnspecifiedType(name);
  // Runtime block layout (S02.2.R02, runtime-abi §14): a 16-byte header {rc, len} followed
  // by the element data at the element-aligned data offset.
  const bool has_element = types_.valid(info.element);
  const std::uint64_t element_align =
      has_element && types_.info(info.element).align != 0 ? types_.info(info.element).align
                                                          : 1;
  const std::uint64_t data_offset =
      ((16 + element_align - 1) / element_align) * element_align;
  const std::uint64_t block_align = std::max<std::uint64_t>(16, element_align);
  llvm::DIType* word = builder_.createBasicType("u64", 64, llvm::dwarf::DW_ATE_unsigned);
  std::vector<llvm::Metadata*> members;
  members.push_back(builder_.createMemberType(
      scope_, "rc", file_, 0, 64, 64, 0, llvm::DINode::FlagZero, word));
  members.push_back(builder_.createMemberType(
      scope_, "len", file_, 0, 64, 64, 64, llvm::DINode::FlagZero, word));
  if (llvm::DIType* element = di_type(info.element); element != nullptr) {
    // Flexible array member: count -1 is DWARF's unspecified count, as for a C FAM.
    std::vector<llvm::Metadata*> subscripts;
    subscripts.push_back(builder_.getOrCreateSubrange(0, -1));
    llvm::DIType* data = builder_.createArrayType(
        0, static_cast<std::uint32_t>(element_align * 8), element,
        builder_.getOrCreateArray(subscripts));
    members.push_back(builder_.createMemberType(
        scope_, "data", file_, 0, 0, static_cast<std::uint32_t>(element_align * 8),
        data_offset * 8, llvm::DINode::FlagZero, data));
  }
  const std::string_view element_name =
      has_element ? types_.name(info.element) : std::string_view{};
  strings_.push_back("muc_array<" + std::string(element_name) + ">");
  const llvm::StringRef header_name(strings_.back());
  return builder_.createStructType(
      scope_, header_name, file_, 0, data_offset * 8,
      static_cast<std::uint32_t>(block_align * 8), llvm::DINode::FlagZero, nullptr,
      builder_.getOrCreateArray(members), 0, nullptr, header_name);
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

llvm::DIType* DebugInfoBuilder::di_variant(TypeId id, llvm::StringRef name,
                                           const TypeInfo& info) {
  if (file_ == nullptr || scope_ == nullptr) return builder_.createUnspecifiedType(name);
  if (building_.contains(id.value())) return builder_.createUnspecifiedType(name);
  building_.insert(id.value());
  const std::uint32_t align =
      static_cast<std::uint32_t>((info.align == 0 ? 1 : info.align) * 8);
  // The payload area holds one alternative at a time: model it as a union whose
  // members are the alternatives' payload structs, all starting at payload offset 0.
  std::vector<llvm::Metadata*> union_members;
  std::uint64_t payload_bits = 0;
  for (const VariantAlt& alternative : info.alternatives) {
    if (alternative.payload.empty()) continue;
    std::vector<llvm::Metadata*> members;
    std::uint64_t alternative_bits = 0;
    std::uint32_t alternative_align = 1;
    for (std::size_t index = 0; index < alternative.payload.size(); ++index) {
      llvm::DIType* payload_type = di_type(alternative.payload[index]);
      if (payload_type == nullptr) continue;
      const TypeInfo& payload_info = types_.info(alternative.payload[index]);
      const std::uint32_t payload_align = payload_info.align == 0 ? 1 : payload_info.align;
      const std::uint64_t offset_bits =
          static_cast<std::uint64_t>(
              index < alternative.payload_offsets.size()
                  ? alternative.payload_offsets[index]
                  : 0) *
          8;
      members.push_back(builder_.createMemberType(
          scope_, llvm::StringRef{}, file_, 0, payload_info.bits,
          static_cast<std::uint32_t>(payload_align * 8), offset_bits,
          llvm::DINode::FlagZero, payload_type));
      alternative_bits = std::max(alternative_bits, offset_bits + payload_info.bits);
      alternative_align = std::max(alternative_align, payload_align);
    }
    if (members.empty()) continue;
    strings_.push_back(name.str() + "." + alternative.name);
    llvm::StringRef alternative_name(strings_.back());
    llvm::DIType* payload = builder_.createStructType(
        scope_, alternative_name, file_, 0, alternative_bits,
        static_cast<std::uint32_t>(alternative_align * 8), llvm::DINode::FlagZero, nullptr,
        builder_.getOrCreateArray(members), 0, nullptr, alternative_name);
    union_members.push_back(builder_.createMemberType(
        scope_, llvm::StringRef{}, file_, 0, alternative_bits,
        static_cast<std::uint32_t>(alternative_align * 8), 0, llvm::DINode::FlagZero,
        payload));
    payload_bits = std::max(payload_bits, alternative_bits);
  }
  std::vector<llvm::Metadata*> outer;
  const bool niche = info.is_niche_variant;
  if (!niche) {
    outer.push_back(builder_.createMemberType(
        scope_, "tag", file_, 0, 32, 32, 0, llvm::DINode::FlagZero,
        di_type(types_.uint_type())));
  }
  if (!union_members.empty()) {
    const std::uint64_t payload_offset_bits =
        static_cast<std::uint64_t>(niche ? 0 : info.payload_offset) * 8;
    const std::uint64_t union_bits =
        info.bits > payload_offset_bits ? info.bits - payload_offset_bits : payload_bits;
    llvm::DIType* payload_union = builder_.createUnionType(
        scope_, llvm::StringRef{}, file_, 0, union_bits, align, llvm::DINode::FlagZero,
        builder_.getOrCreateArray(union_members), 0, llvm::StringRef{});
    outer.push_back(builder_.createMemberType(
        scope_, "payload", file_, 0, union_bits, align, payload_offset_bits,
        llvm::DINode::FlagZero, payload_union));
  }
  llvm::DIType* result = builder_.createStructType(
      scope_, name, file_, 0, info.bits, align, llvm::DINode::FlagZero, nullptr,
      builder_.getOrCreateArray(outer), 0, nullptr, name);
  building_.erase(id.value());
  cache_[id.value()] = result;
  return result;
}

std::vector<llvm::DIScope*> DebugInfoBuilder::create_lexical_scopes(
    const mir::MirFunction& function, llvm::DISubprogram* subprogram, llvm::DIFile* file) {
  std::vector<llvm::DIScope*> scopes;
  if (subprogram == nullptr || file == nullptr || function.scopes.empty()) return scopes;
  scopes.reserve(function.scopes.size());
  scopes.push_back(subprogram);
  for (std::size_t i = 1; i < function.scopes.size(); ++i) {
    const mir::MirScope& scope = function.scopes[i];
    llvm::DIScope* parent = subprogram;
    if (scope.parent < scopes.size() && scopes[scope.parent] != nullptr) {
      parent = scopes[scope.parent];
    }
    unsigned line = 0;
    unsigned column = 0;
    if (scope.span.valid()) {
      const LineColumn position = sources_.line_column(scope.span);
      line = position.line;
      column = position.column;
    }
    scopes.push_back(builder_.createLexicalBlock(parent, file, line, column));
  }
  return scopes;
}

void DebugInfoBuilder::emit_variables(const mir::MirFunction& function,
                                      const StringInterner& interner,
                                      const std::vector<llvm::AllocaInst*>& slots,
                                      llvm::DISubprogram* subprogram, llvm::DIFile* file,
                                      llvm::BasicBlock* entry, unsigned line,
                                      unsigned column,
                                      const std::vector<llvm::DIScope*>& scopes) {
  if (subprogram == nullptr || file == nullptr || entry == nullptr) return;
  if (slots.size() != function.locals.size()) return;
  llvm::DIExpression* expression = builder_.createExpression();
  const auto is_named = [&](const mir::MirLocal& local) {
    return !local.is_temp && local.name.valid() && !local.is_trusted;
  };
  const auto position_of = [&](const mir::MirLocal& local) {
    return local.span.valid() ? sources_.line_column(local.span)
                              : LineColumn{line, column};
  };
  // A local belongs to the innermost lexical block containing its declaration.
  const auto scope_of = [&](const mir::MirLocal& local) -> llvm::DIScope* {
    const std::uint32_t id = debug_scope_for_span(function, local.span);
    if (id < scopes.size() && scopes[id] != nullptr) return scopes[id];
    return subprogram;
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
    const LineColumn position = position_of(local);
    llvm::DILocalVariable* variable = builder_.createParameterVariable(
        subprogram, name, static_cast<unsigned>(index + 1), file, position.line, type,
        /*AlwaysPreserve=*/false, flags);
    llvm::DILocation* location =
        llvm::DILocation::get(context_, position.line, position.column, subprogram);
    builder_.insertDeclare(slots.at(local_index), variable, expression, location, entry);
  }

  for (std::size_t index = 0; index < function.locals.size(); ++index) {
    const mir::MirLocal& local = function.locals[index];
    if (local.is_param || !is_named(local)) continue;
    llvm::DIType* type = di_type(local.type);
    if (type == nullptr) continue;
    const std::string_view raw_name = interner.view(local.name);
    const llvm::StringRef name(raw_name.data(), raw_name.size());
    const LineColumn position = position_of(local);
    llvm::DIScope* local_scope = scope_of(local);
    llvm::DILocalVariable* variable = builder_.createAutoVariable(
        local_scope, name, file, position.line, type, /*AlwaysPreserve=*/false);
    llvm::DILocation* location =
        llvm::DILocation::get(context_, position.line, position.column, local_scope);
    builder_.insertDeclare(slots.at(index), variable, expression, location, entry);
  }
}

}  // namespace muc