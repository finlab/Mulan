// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the LLVM code generator entry point
// not:       the generator implementation (codegen_internal.hpp and codegen_*.cpp)
// pass:      codegen
// concept:   LLVM code generation

#include "codegen/llvm_codegen.hpp"

#include "codegen/codegen_internal.hpp"

namespace muc {

CodegenResult codegen_llvm(const mir::MirUnit& unit, const TypeTable& types,
                           const TargetInfo& target, const StringInterner& interner,
                           const SourceManager& sources,
                           const std::filesystem::path& object_path, OptLevel opt,
                           bool debug_info, bool mingw_windows, bool single_thread,
                           bool debug_allocator) {
  CodegenResult result;
  codegen_detail::Generator generator(unit, types, target, interner, sources, opt, debug_info,
                                      mingw_windows, single_thread, debug_allocator);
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
  result.uses_gate_runtime = generator.uses_gate_runtime();
  // The wait/wake hooks live in the task runtime object; link it when referenced by
  // library code (std.sync/std.channel) even if the module spawns no tasks itself.
  result.uses_task_runtime =
      generator.uses_task_runtime() || result.ir.find("@muc_rt_wait32") != std::string::npos ||
      result.ir.find("@muc_rt_wake32") != std::string::npos ||
      result.ir.find("@muc_task_") != std::string::npos ||
      result.ir.find("@muc_rt_thread") != std::string::npos ||
      result.ir.find("@muc_rt_task") != std::string::npos;
  result.ok = true;
  return result;
}

}  // namespace muc
