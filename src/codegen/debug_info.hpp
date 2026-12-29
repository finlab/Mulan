// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      DWARF types, subroutine signatures, and variable DIEs for -g
// not:       line tables/subprogram attachment (codegen/llvm_codegen.cpp) or MIR lowering
// pass:      codegen
// concept:   debug information

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <llvm/ADT/StringRef.h>

#include "base/id.hpp"
#include "types/type_table.hpp"

namespace llvm {
class AllocaInst;
class BasicBlock;
class DIBuilder;
class DIFile;
class DIScope;
class DISubprogram;
class DISubroutineType;
class DIType;
class LLVMContext;
}  // namespace llvm

namespace muc {

class SourceManager;
class StringInterner;

namespace mir {
struct MirFunction;
}  // namespace mir

// The innermost lexical scope of `function` whose span contains `span`; 0 is the function
// body (the subprogram scope) and is also the fallback.
[[nodiscard]] std::uint32_t debug_scope_for_span(const mir::MirFunction& function, Span span);

// Builds DWARF metadata for a function's signature, parameters, and locals. The type cache is
// keyed by TypeId; scalars, pointers, structs, unions, arrays, enums, and class objects get real
// DIEs, with name-only fallbacks for handle/composite kinds that are still opaque.
class DebugInfoBuilder {
 public:
  DebugInfoBuilder(const TypeTable& types, llvm::DIBuilder& builder,
                   llvm::LLVMContext& context, llvm::DIScope* scope, llvm::DIFile* file,
                   const SourceManager& sources,
                   std::function<llvm::DIFile*(Span)> file_for = {})
      : types_(types),
        builder_(builder),
        context_(context),
        scope_(scope),
        file_(file),
        sources_(sources),
        file_for_(std::move(file_for)) {}

  [[nodiscard]] llvm::DIType* di_type(TypeId id);
  [[nodiscard]] llvm::DISubroutineType* signature(const mir::MirFunction& function);
  // Creates one DILexicalBlock per MirScope (index 0 is the subprogram itself).
  [[nodiscard]] std::vector<llvm::DIScope*> create_lexical_scopes(
      const mir::MirFunction& function, llvm::DISubprogram* subprogram, llvm::DIFile* file);
  void emit_variables(const mir::MirFunction& function, const StringInterner& interner,
                      const std::vector<llvm::AllocaInst*>& slots,
                      llvm::DISubprogram* subprogram, llvm::DIFile* file,
                      llvm::BasicBlock* entry, unsigned line, unsigned column,
                      const std::vector<llvm::DIScope*>& scopes);

 private:
  [[nodiscard]] llvm::DIType* di_aggregate(TypeId id, llvm::StringRef name,
                                           const TypeInfo& info, bool is_union);
  [[nodiscard]] llvm::DIType* di_class_object(TypeId id, llvm::StringRef name,
                                              const TypeInfo& info);
  [[nodiscard]] llvm::DIType* di_handle_struct(TypeId id, llvm::StringRef name,
                                               const TypeInfo& info,
                                               std::initializer_list<llvm::StringRef> members);
  [[nodiscard]] llvm::DIType* di_array_header(llvm::StringRef name, const TypeInfo& info);
  [[nodiscard]] llvm::DIType* di_variant(TypeId id, llvm::StringRef name,
                                         const TypeInfo& info);
  [[nodiscard]] llvm::DIType* forward_decl(TypeId id, llvm::StringRef name, bool is_union);

  const TypeTable& types_;
  llvm::DIBuilder& builder_;
  llvm::LLVMContext& context_;
  llvm::DIScope* scope_ = nullptr;
  llvm::DIFile* file_ = nullptr;
  const SourceManager& sources_;
  // Resolves the DIFile of a declaration span (null when the generator has no file for it).
  std::function<llvm::DIFile*(Span)> file_for_;
  std::unordered_map<std::uint32_t, llvm::DIType*> cache_;
  // DIBuilder resolves StringRefs at finalize; synthesized DIE names must outlive it.
  std::deque<std::string> strings_;
  std::unordered_set<std::uint32_t> building_;
  std::unordered_map<std::uint32_t, llvm::DIType*> forwards_;
  std::unordered_map<std::uint32_t, llvm::DIType*> objects_;
};

}  // namespace muc