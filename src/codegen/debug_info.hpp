// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      DWARF types, subroutine signatures, and variable DIEs for -g
// not:       line tables/subprogram attachment (codegen/llvm_codegen.cpp) or MIR lowering
// pass:      codegen
// concept:   debug information

#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "base/id.hpp"
#include "types/type_table.hpp"

namespace llvm {
class AllocaInst;
class BasicBlock;
class DIBuilder;
class DIFile;
class DISubprogram;
class DISubroutineType;
class DIType;
class LLVMContext;
}  // namespace llvm

namespace muc {

class StringInterner;

namespace mir {
struct MirFunction;
}  // namespace mir

// Builds DWARF metadata for a function's signature, parameters, and locals. The type cache is
// keyed by TypeId; this phase covers scalars and pointers and uses truthful opaque fallbacks for
// composite/handle types.
class DebugInfoBuilder {
 public:
  DebugInfoBuilder(const TypeTable& types, llvm::DIBuilder& builder,
                   llvm::LLVMContext& context)
      : types_(types), builder_(builder), context_(context) {}

  [[nodiscard]] llvm::DIType* di_type(TypeId id);
  [[nodiscard]] llvm::DISubroutineType* signature(const mir::MirFunction& function);
  void emit_variables(const mir::MirFunction& function, const StringInterner& interner,
                      const std::vector<llvm::AllocaInst*>& slots,
                      llvm::DISubprogram* subprogram, llvm::DIFile* file,
                      llvm::BasicBlock* entry, unsigned line, unsigned column);

 private:
  const TypeTable& types_;
  llvm::DIBuilder& builder_;
  llvm::LLVMContext& context_;
  std::unordered_map<std::uint32_t, llvm::DIType*> cache_;
};

}  // namespace muc