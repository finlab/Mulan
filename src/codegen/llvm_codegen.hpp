// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      MIR → LLVM IR, IR optimization, and object emission for the current target
// not:       ABI lowering beyond C-by-value, safety checks, EH
// pass:      codegen
// concept:   LLVM codegen

#pragma once

#include <filesystem>
#include <string>

#include "config/build_config.hpp"
#include "config/target_info.hpp"
#include "mir/mir.hpp"
#include "source/source_manager.hpp"
#include "types/type_table.hpp"

namespace muc {

class StringInterner;

struct CodegenResult {
  bool ok = false;
  std::string error;
  std::string ir;                 // module text, for --dump-llvm and tests
  std::string llvm_data_layout;   // what the target machine reports
  // The module references muc_rt_gate_* (shared class gate paths) and must link the
  // embedded sync runtime.
  bool uses_gate_runtime = false;
  bool uses_task_runtime = false;
};

// `object_path` may be empty to generate IR only. The TargetInfo data layout is checked
// against the target machine's; a mismatch is reported rather than silently ignored.
// `mingw_windows` selects the windows-gnu environment for object emission when the host
// linker is MinGW (it provides ___chkstk_ms, not the MSVC __chkstk).
// `single_thread` makes reference-count updates plain (non-atomic) loads and stores.
[[nodiscard]] CodegenResult codegen_llvm(const mir::MirUnit& unit, const TypeTable& types,
                                         const TargetInfo& target, const StringInterner& interner,
                                         const SourceManager& sources,
                                         const std::filesystem::path& object_path,
                                         OptLevel opt = OptLevel::O0,
                                         bool debug_info = false,
                                         bool mingw_windows = false,
                                         bool single_thread = false,
                                         bool debug_allocator = false);

}  // namespace muc
