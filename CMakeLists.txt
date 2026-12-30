cmake_minimum_required(VERSION 3.20)

# Single source of truth for the version: the VERSION file at the repository root.
#   version = <major.minor.patch>  milestone version; changes only when the user sets one
#   build   = <n>                  monotonic build counter; +1 per completed logical task
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" MUC_VERSION_FILE)
string(REGEX MATCH "version[ \t]*=[ \t]*([0-9]+\\.[0-9]+\\.[0-9]+)" _muc_v "${MUC_VERSION_FILE}")
if(NOT CMAKE_MATCH_1)
  message(FATAL_ERROR "muc: VERSION has no `version = major.minor.patch` line")
endif()
set(MUC_VERSION "${CMAKE_MATCH_1}")
string(REGEX MATCH "build[ \t]*=[ \t]*([0-9]+)" _muc_b "${MUC_VERSION_FILE}")
if(NOT CMAKE_MATCH_1)
  message(FATAL_ERROR "muc: VERSION has no `build = <n>` line")
endif()
set(MUC_BUILD "${CMAKE_MATCH_1}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(muc VERSION ${MUC_VERSION} LANGUAGES C CXX)
enable_language(ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

# ---- LLVM is the only backend (required) ----
# Ways to point at it (any one is enough):
#   - -DLLVM_DIR=<path>/lib/cmake/llvm
#   - the LLVM_DIR environment variable
#   - the default MSYS2 UCRT64 install location (probed automatically on Windows)
if(NOT LLVM_DIR)
  # Windows uses MSYS2 UCRT64 exclusively (matching CI); do not silently pick another
  # MSYS2 prefix that would be mixed with a UCRT64 compiler.
  foreach(_llvm_hint
      "C:/msys64/ucrt64/lib/cmake/llvm")
    if(EXISTS "${_llvm_hint}/LLVMConfig.cmake")
      set(LLVM_DIR "${_llvm_hint}" CACHE PATH "LLVM cmake dir")
      break()
    endif()
  endforeach()
  unset(_llvm_hint)
endif()
find_package(LLVM CONFIG REQUIRED)
if(LLVM_PACKAGE_VERSION VERSION_LESS 17)
  message(FATAL_ERROR "muc: LLVM >= 17 is required, found ${LLVM_PACKAGE_VERSION}")
endif()
message(STATUS "muc: LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_INSTALL_PREFIX})")

if(WIN32 AND MINGW)
  # Mixing MSYS2 prefixes (for example UCRT64 LLVM with MinGW64 GCC) links against
  # incompatible C++ runtimes; fail with the exact fix instead of a late linker error.
  file(TO_CMAKE_PATH "${CMAKE_CXX_COMPILER}" _muc_cxx_path)
  file(TO_CMAKE_PATH "${LLVM_INSTALL_PREFIX}" _muc_llvm_path)
  string(TOLOWER "${_muc_cxx_path}" _muc_cxx_lower)
  string(TOLOWER "${_muc_llvm_path}" _muc_llvm_lower)
  if(_muc_cxx_lower MATCHES "/ucrt64(/|$)" AND NOT _muc_llvm_lower MATCHES "/ucrt64(/|$)")
    message(FATAL_ERROR
      "muc: Windows builds use MSYS2 UCRT64, but compiler '${CMAKE_CXX_COMPILER}' and "
      "LLVM '${LLVM_INSTALL_PREFIX}' are from different prefixes. "
      "Pass -DLLVM_DIR=C:/msys64/ucrt64/lib/cmake/llvm .")
  endif()
  if(_muc_llvm_lower MATCHES "/ucrt64(/|$)" AND NOT _muc_cxx_lower MATCHES "/ucrt64(/|$)")
    message(FATAL_ERROR
      "muc: Windows builds use MSYS2 UCRT64, but LLVM '${LLVM_INSTALL_PREFIX}' is UCRT64 "
      "while compiler '${CMAKE_CXX_COMPILER}' is not. "
      "Use C:/msys64/ucrt64/bin/gcc.exe and C:/msys64/ucrt64/bin/g++.exe (or the UCRT64 shell).")
  endif()
  unset(_muc_cxx_path)
  unset(_muc_llvm_path)
  unset(_muc_cxx_lower)
  unset(_muc_llvm_lower)
endif()

# Compiler and linker settings are identical for the binary and the tests; differences in
# warnings between them would let a test-only warning slip past CI.
if(MSVC)
  add_compile_options(/W4 /permissive-)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---- Linker ----
# Linking muc.exe and muc_unit_tests.exe is the bulk of an incremental rebuild (GNU ld takes
# ~12 of ~14 s for a one-file change here; lld takes ~4 of ~9 s). Use lld when the toolchain
# has it and fall back silently otherwise; -DMUC_USE_LLD=OFF keeps the platform default.
option(MUC_USE_LLD "Link with lld when the toolchain provides it" ON)
if(MUC_USE_LLD AND NOT MSVC)
  find_program(MUC_LLD_EXE NAMES ld.lld lld)
  if(MUC_LLD_EXE)
    add_link_options(-fuse-ld=lld)
    message(STATUS "muc: linking with lld (${MUC_LLD_EXE})")
  endif()
endif()

# The pipeline is built bottom-up: base -> config -> source -> diag -> syntax -> ... A module
# may only include headers of modules below it and its own.
add_library(muc_core STATIC
  src/base/string_interner.cpp
  src/source/source_manager.cpp
  src/source/directive.cpp
  src/source/directive_eval.cpp
  src/config/target_info.cpp
  src/diag/diagnostic.cpp
  src/diag/diagnostic_sink.cpp
  src/syntax/lex/token.cpp
  src/syntax/lex/lexer.cpp
  src/syntax/parse/parser.cpp
  src/syntax/parse/parser_fstring.cpp
  src/syntax/parse/parser_lookahead.cpp
  src/syntax/parse/parser_decl.cpp
  src/syntax/parse/parser_decl_aggregate.cpp
  src/syntax/parse/parser_decl_promote.cpp
  src/syntax/parse/parser_decl_enum.cpp
  src/syntax/parse/parser_type.cpp
  src/syntax/parse/parser_stmt.cpp
  src/syntax/parse/parser_match.cpp
  src/syntax/parse/parser_expr.cpp
  src/load/unit_loader.cpp
  src/types/type_table.cpp
  src/types/type_table_construct.cpp
  src/hir/hir.cpp
  src/hir/directive_layout.cpp
  src/hir/builder/detail.cpp
  src/hir/builder/driver.cpp
  src/hir/builder/para.cpp
  src/hir/builder/task.cpp
  src/hir/builder/operator.cpp
  src/hir/builder/comptime.cpp
  src/hir/builder/decl_type.cpp
  src/hir/builder/aggregate_construct.cpp
  src/hir/builder/reserved_names.cpp
  src/hir/builder/anonymous_union.cpp
  src/hir/builder/promote.cpp
  src/hir/builder/conformance.cpp
  src/hir/builder/symbols.cpp
  src/hir/builder/extensions.cpp
  src/hir/builder/alias_graph.cpp
  src/hir/builder/interface_extensions.cpp
  src/hir/builder/extension_evidence.cpp
  src/hir/builder/std_protocols.cpp
  src/hir/builder/functions.cpp
  src/hir/builder/globals.cpp
  src/hir/builder/static_data.cpp
  src/hir/builder/unit_init.cpp
  src/hir/builder/member_init.cpp
  src/hir/builder/builtins.cpp
  src/hir/builder/atomic.cpp
  src/hir/builder/bodies.cpp
  src/hir/builder/guard.cpp
  src/hir/builder/generic_shadow.cpp
  src/hir/builder/derived.cpp
  src/hir/builder/inference.cpp
  src/hir/builder/generic.cpp
  src/hir/builder/generic_call.cpp
  src/hir/builder/traits.cpp
  src/hir/builder/atomic_traits.cpp
  src/hir/builder/std_capabilities.cpp
  src/hir/builder/shared_capabilities.cpp
  src/hir/builder/instantiate_interface.cpp
  src/hir/builder/instantiate_type.cpp
  src/hir/builder/type.cpp
  src/hir/builder/convert.cpp
  src/hir/builder/argument.cpp
  src/hir/builder/stmt.cpp
  src/hir/builder/place.cpp
  src/hir/builder/assign.cpp
  src/hir/builder/for.cpp
  src/hir/builder/match.cpp
  src/hir/builder/match_variant.cpp
  src/hir/builder/value_block.cpp
  src/hir/builder/if_expr.cpp
  src/hir/builder/divergence.cpp
  src/hir/builder/expr_type.cpp
  src/hir/builder/infer_expr.cpp
  src/hir/builder/infer_generic.cpp
  src/hir/builder/infer_call.cpp
  src/hir/builder/overload_solver.cpp
  src/hir/builder/overload_args.cpp
  src/hir/builder/generic_constraints.cpp
  src/hir/builder/escape.cpp
  src/hir/builder/lambda.cpp
  src/hir/builder/expr.cpp
  src/hir/builder/expr_literal.cpp
  src/hir/builder/format.cpp
  src/hir/builder/expr_name.cpp
  src/hir/builder/expr_ops.cpp
  src/hir/builder/expr_aggregate.cpp
  src/hir/builder/array_literal.cpp
  src/hir/builder/expr_call.cpp
  src/hir/builder/expr_call_name.cpp
  src/hir/builder/expr_call_named.cpp
  src/hir/builder/expr_call_generic.cpp
  src/hir/builder/nonbinary.cpp
  src/hir/hir_printer.cpp
  src/hir/hir_references.cpp
  src/hir/hir_verify.cpp
  src/mir/mir_lower.cpp
  src/mir/mir_lower_function.cpp
  src/mir/mir_lower_class_rc.cpp
  src/mir/mir_lower_drop.cpp
  src/mir/mir_lower_stmt.cpp
  src/mir/mir_lower_init.cpp
  src/mir/mir_lower_place.cpp
  src/mir/mir_lower_expr.cpp
  src/mir/mir_lower_expr_category.cpp
  src/mir/mir_lower_call_args.cpp
  src/mir/mir_printer.cpp
  src/mir/mir_verify.cpp
  src/mir/mir_verify_core.cpp
  src/mir/mir_verify_type.cpp
  src/mir/mir_verify_checks.cpp
  src/mir/mir_verify_init.cpp
  src/codegen/llvm_codegen.cpp
  src/codegen/codegen_generator.cpp
  src/codegen/codegen_function.cpp
  src/codegen/codegen_runtime.cpp
  src/codegen/codegen_eh.cpp
  src/codegen/codegen_expr.cpp
  src/codegen/codegen_stmt.cpp
  src/codegen/codegen_exc_state.cpp
  src/codegen/codegen_aggregate.cpp
  src/codegen/codegen_cabi.cpp
  src/codegen/debug_info.cpp
)
target_include_directories(muc_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(muc_core PUBLIC
  MUC_VERSION="${MUC_VERSION}"
  MUC_BUILD=${MUC_BUILD}
)
separate_arguments(LLVM_DEFS_LIST NATIVE_COMMAND "${LLVM_DEFINITIONS}")
target_include_directories(muc_core SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_definitions(muc_core PRIVATE ${LLVM_DEFS_LIST})

if(TARGET LLVM)
  set(MUC_LLVM_LIBS LLVM)
else()
  llvm_map_components_to_libnames(MUC_LLVM_LIBS core support target passes transformutils
                                  analysis scalaropts ipo instcombine vectorize)
  foreach(_target IN LISTS LLVM_TARGETS_TO_BUILD)
    string(TOLOWER "${_target}" _target_lower)
    list(APPEND MUC_LLVM_LIBS
      "${_target_lower}codegen" "${_target_lower}desc"
      "${_target_lower}info" "${_target_lower}asmprinter" "${_target_lower}asmparser")
  endforeach()
  unset(_target)
  unset(_target_lower)
endif()

# Runtime DLLs that the toolchain and LLVM load from their `bin` directory. Git for Windows
# and MSYS2 both provide a `mingw64/bin` on PATH; when Git's directory wins the search, the
# loader picks its older libwinpthread-1.dll, which lacks nanosleep64, and the process dies
# at startup with STATUS_ENTRYPOINT_NOT_FOUND (0xc0000139). The application directory is
# searched before PATH, so copying the runtime next to our executables pins the toolchain
# the binaries were actually built with.
function(muc_copy_runtime_dlls target)
  if(NOT MINGW)
    return()
  endif()
  get_filename_component(_compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  set(_dll_dirs "${_compiler_bin}")
  if(LLVM_TOOLS_BINARY_DIR AND NOT LLVM_TOOLS_BINARY_DIR STREQUAL _compiler_bin)
    list(PREPEND _dll_dirs "${LLVM_TOOLS_BINARY_DIR}")
  endif()
  foreach(_dll
      libwinpthread-1.dll libstdc++-6.dll libgcc_s_seh-1.dll
      libffi-8.dll zlib1.dll libzstd.dll libxml2-16.dll)
    foreach(_dir IN LISTS _dll_dirs)
      if(EXISTS "${_dir}/${_dll}")
        add_custom_command(TARGET ${target} POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_dir}/${_dll}" "$<TARGET_FILE_DIR:${target}>/${_dll}"
          VERBATIM)
        break()
      endif()
    endforeach()
  endforeach()
endfunction()

# The exception runtime is embedded in the driver: `muc build --eh=unwind` writes the
# sources to a cache and compiles them with the target C compiler, so the compiler stays a
# single binary. Regenerate whenever a runtime source changes.
set(MUC_EH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/runtime/eh")
file(READ "${MUC_EH_DIR}/muc_eh.h" MUC_EH_HEADER_TEXT)
file(READ "${MUC_EH_DIR}/muc_eh.c" MUC_EH_SOURCE_TEXT)
file(READ "${MUC_EH_DIR}/muc_eh_seh.c" MUC_EH_SEH_TEXT)
set(MUC_SYNC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/runtime/sync")
file(READ "${MUC_SYNC_DIR}/muc_gate.h" MUC_SYNC_HEADER_TEXT)
file(READ "${MUC_SYNC_DIR}/muc_gate.c" MUC_SYNC_SOURCE_TEXT)
set(MUC_TASK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/runtime/task")
file(READ "${MUC_TASK_DIR}/muc_task.h" MUC_TASK_HEADER_TEXT)
file(READ "${MUC_TASK_DIR}/muc_task_sync.h" MUC_TASK_SYNC_HEADER_TEXT)
file(READ "${MUC_TASK_DIR}/muc_context.h" MUC_TASK_CONTEXT_HEADER_TEXT)
file(READ "${MUC_TASK_DIR}/muc_task.c" MUC_TASK_SOURCE_TEXT)
file(READ "${MUC_TASK_DIR}/muc_context_x86_64.S" MUC_TASK_CONTEXT_SOURCE_TEXT)
file(READ "${MUC_TASK_DIR}/muc_context_aarch64.S" MUC_TASK_CONTEXT_AARCH64_SOURCE_TEXT)
file(READ "${MUC_TASK_DIR}/descriptor_name.c" MUC_TASK_DESCRIPTOR_NAME_TEXT)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/runtime_sources.hpp"
"// generated from runtime/eh and runtime/sync by CMake; do not edit
#pragma once
namespace muc::runtime_src {
inline constexpr const char* kHeader = R\"MUC_EH_HDR(${MUC_EH_HEADER_TEXT})MUC_EH_HDR\";
inline constexpr const char* kSource = R\"MUC_EH_SRC(${MUC_EH_SOURCE_TEXT})MUC_EH_SRC\";
inline constexpr const char* kSeh = R\"MUC_EH_SEH(${MUC_EH_SEH_TEXT})MUC_EH_SEH\";
inline constexpr const char* kSyncHeader = R\"MUC_SYNC_HDR(${MUC_SYNC_HEADER_TEXT})MUC_SYNC_HDR\";
inline constexpr const char* kSyncSource = R\"MUC_SYNC_SRC(${MUC_SYNC_SOURCE_TEXT})MUC_SYNC_SRC\";
inline constexpr const char* kTaskHeader = R\"MUC_TASK_HDR(${MUC_TASK_HEADER_TEXT})MUC_TASK_HDR\";
inline constexpr const char* kTaskSyncHeader = R\"MUC_TSYNC_HDR(${MUC_TASK_SYNC_HEADER_TEXT})MUC_TSYNC_HDR\";
inline constexpr const char* kTaskContextHeader = R\"MUC_TASK_CTX_HDR(${MUC_TASK_CONTEXT_HEADER_TEXT})MUC_TASK_CTX_HDR\";
inline constexpr const char* kTaskSource = R\"MUC_TASK_SRC(${MUC_TASK_SOURCE_TEXT})MUC_TASK_SRC\";
inline constexpr const char* kTaskContextSource = R\"MUC_TASK_CTX_SRC(${MUC_TASK_CONTEXT_SOURCE_TEXT})MUC_TASK_CTX_SRC\";
inline constexpr const char* kTaskContextAarch64Source = R\"MUC_CTX_A64(${MUC_TASK_CONTEXT_AARCH64_SOURCE_TEXT})MUC_CTX_A64\";
inline constexpr const char* kTaskDescriptorNameSource = R\"MUC_DESC_SRC(${MUC_TASK_DESCRIPTOR_NAME_TEXT})MUC_DESC_SRC\";
}
")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${MUC_EH_DIR}/muc_eh.h" "${MUC_EH_DIR}/muc_eh.c" "${MUC_EH_DIR}/muc_eh_seh.c"
  "${MUC_SYNC_DIR}/muc_gate.h" "${MUC_SYNC_DIR}/muc_gate.c"
  "${MUC_TASK_DIR}/muc_task.h" "${MUC_TASK_DIR}/muc_task_sync.h"
  "${MUC_TASK_DIR}/muc_context.h" "${MUC_TASK_DIR}/muc_task.c"
  "${MUC_TASK_DIR}/muc_context_x86_64.S" "${MUC_TASK_DIR}/muc_context_aarch64.S"
  "${MUC_TASK_DIR}/descriptor_name.c")

add_executable(muc
  src/main.cpp
  src/driver_tools.cpp
  src/driver_test_runner.cpp
  src/driver_eh_runtime.cpp)
target_include_directories(muc PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
# Development-tree standard library root, used when the driver runs outside the source
# tree (CTest runs from the build directory). `-I` and the relative `libs` root win first.
target_compile_definitions(muc PRIVATE
  MUC_SOURCE_LIBS="${CMAKE_CURRENT_SOURCE_DIR}/libs")
target_link_libraries(muc PRIVATE muc_core ${MUC_LLVM_LIBS})
if(WIN32)
  target_link_libraries(muc PRIVATE shell32)
endif()
muc_copy_runtime_dlls(muc)
# Nested input recurses; 32 MB keeps the default 256-level limit stack-safe.
if(MINGW)
  target_link_options(muc PRIVATE -Wl,--stack,33554432)
elseif(MSVC)
  target_link_options(muc PRIVATE /STACK:33554432)
endif()

option(MUC_BUILD_TESTS "Build the C++ unit tests" ON)
if(MUC_BUILD_TESTS)
  enable_testing()

  add_executable(muc_unit_tests
    tests/unit/test_main.cpp
    tests/unit/base_test.cpp
    tests/unit/source_test.cpp
    tests/unit/directive_test.cpp
    tests/unit/directive_layout_test.cpp
    tests/unit/loader_test.cpp
    tests/unit/target_info_test.cpp
    tests/unit/diagnostic_test.cpp
    tests/unit/lexer_test.cpp
    tests/unit/parser_test.cpp
    tests/unit/type_table_test.cpp
    tests/unit/inference_test.cpp
    tests/unit/hir_test.cpp
    tests/unit/mir_test.cpp
    tests/unit/codegen_test.cpp
    tests/unit/eh_runtime_test.cpp
    runtime/eh/muc_eh.c
    runtime/task/descriptor_name.c
  )
  # The task runtime ships x86_64 (Windows/System V) and aarch64 (Linux/macOS) context
  # switches. x86_64 macOS and other architectures keep their test targets buildable
  # without the task-runtime tests.
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$"
     OR (NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$"))
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
      set(MUC_UNIT_TASK_CONTEXT_ASM runtime/task/muc_context_aarch64.S)
    else()
      set(MUC_UNIT_TASK_CONTEXT_ASM runtime/task/muc_context_x86_64.S)
    endif()
    target_sources(muc_unit_tests PRIVATE
      tests/unit/task_runtime_test.cpp
      runtime/task/muc_task.c
      ${MUC_UNIT_TASK_CONTEXT_ASM}
      runtime/sync/muc_gate.c)
    set_source_files_properties(runtime/sync/muc_gate.c PROPERTIES
      COMPILE_DEFINITIONS MUC_TASK_RUNTIME=1)
  endif()
  if(WIN32)
    target_sources(muc_unit_tests PRIVATE runtime/eh/muc_eh_seh.c)
  endif()
  target_link_libraries(muc_unit_tests PRIVATE muc_core ${MUC_LLVM_LIBS})
  muc_copy_runtime_dlls(muc_unit_tests)
  if(LLVM_TARGETS_TO_BUILD STREQUAL "all" OR "AArch64" IN_LIST LLVM_TARGETS_TO_BUILD)
    target_compile_definitions(muc_unit_tests PRIVATE MUC_TEST_AARCH64_TARGET=1)
  endif()
  target_include_directories(muc_unit_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/eh"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/task"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/sync")
  if(MINGW)
    target_link_options(muc_unit_tests PRIVATE -Wl,--stack,33554432)
  elseif(MSVC)
    target_link_options(muc_unit_tests PRIVATE /STACK:33554432)
  endif()

  add_test(NAME unit COMMAND muc_unit_tests)

  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    # Cases inside a suite are independent, so the runner spreads them over a worker pool
    # (one suite: ~70 s serial, ~8 s at 16 workers here). Capped so that `ctest -j` running
    # several suites at once does not multiply the load by the core count.
    include(ProcessorCount)
    ProcessorCount(_muc_cpu_count)
    if(_muc_cpu_count EQUAL 0)
      set(_muc_cpu_count 4)
    endif()
    if(_muc_cpu_count GREATER 16)
      set(_muc_cpu_count 16)
    endif()
    set(MUC_REGRESSION_JOBS ${_muc_cpu_count} CACHE STRING
        "Worker count passed to the regression runner as --jobs")
    add_test(NAME regression
      COMMAND Python3::Interpreter
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/regression/run.py"
              --muc "$<TARGET_FILE:muc>" --jobs "${MUC_REGRESSION_JOBS}")
    # The default is table-driven unwinding; keep the transitional pending lowering covered
    # until it is removed. macOS hosted runners are scarce and slow; pending lowering is
    # platform-independent and stays covered by the Linux/Windows jobs.
    if(NOT APPLE)
      add_test(NAME regression_pending
        COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/regression/run.py"
                --muc "$<TARGET_FILE:muc>" --eh pending --jobs "${MUC_REGRESSION_JOBS}")
    endif()
    if(NOT APPLE)
      add_test(NAME cli_stdin_cancel_preserves_input
        COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_stdin_cancel.py"
                "$<TARGET_FILE:muc>" "${CMAKE_CURRENT_SOURCE_DIR}/libs"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/stdin_cancel.mu"
                "${CMAKE_CURRENT_BINARY_DIR}/stdin_cancel_preserves_input")
    endif()
  endif()
  add_test(NAME cli_version COMMAND muc --version)
  add_test(NAME cli_list_targets COMMAND muc --list-targets)
  add_test(NAME cli_dump_target COMMAND muc --dump-target aarch64-unknown-linux-gnu)
  set_tests_properties(cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "muc [0-9]+\\.[0-9]+\\.[0-9]+ \\(build [0-9]+\\)")
  set_tests_properties(cli_list_targets PROPERTIES
    PASS_REGULAR_EXPRESSION "x86_64-pc-windows-msvc")
  set_tests_properties(cli_dump_target PROPERTIES
    PASS_REGULAR_EXPRESSION "target aarch64-unknown-linux-gnu")
  add_test(NAME cli_dump_config_release COMMAND muc --dump-config --release)
  set_tests_properties(cli_dump_config_release PROPERTIES
    PASS_REGULAR_EXPRESSION "is_debug_build = false")
  add_test(NAME cli_dump_config_single_thread COMMAND muc --dump-config --single-thread)
  set_tests_properties(cli_dump_config_single_thread PROPERTIES
    PASS_REGULAR_EXPRESSION "is_single_threaded = true")
  add_test(NAME cli_single_thread_task_group_rejected
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--single-thread;--check;${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/single_thread_task_group.mu"
      -DEXPECT_STATUS=1
      "-DEXPECT_REGEX=std\\.task.*not available in single-threaded builds"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  # Safety switches and the exception lowering mode are internal build options, not
  # language-visible build constants: --dump-config prints the seven target/build
  # constants and defines only (18 S18.5.R11.8).
  add_test(NAME cli_dump_config_checks
    COMMAND muc --dump-config --bounds=off --null=off --overflow=on)
  set_tests_properties(cli_dump_config_checks PROPERTIES
    PASS_REGULAR_EXPRESSION "is_debug_build = true"
    FAIL_REGULAR_EXPRESSION "checks\\.|exception_mode")
  add_test(NAME cli_dump_config_eh COMMAND muc --dump-config --eh=unwind)
  set_tests_properties(cli_dump_config_eh PROPERTIES
    PASS_REGULAR_EXPRESSION "is_single_threaded = false"
    FAIL_REGULAR_EXPRESSION "exception_mode")
  add_test(NAME cli_target_dump_config_linux COMMAND muc --target linux --dump-config)
  set_tests_properties(cli_target_dump_config_linux PROPERTIES
    PASS_REGULAR_EXPRESSION "target_os = TargetOS.Linux")
  add_test(NAME cli_target_check_linux
    COMMAND muc --target linux --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/minimal.mu")
  set_tests_properties(cli_target_check_linux PROPERTIES
    PASS_REGULAR_EXPRESSION "ok: ")
  # Pick a target that differs from the host so the native-only guard is exercised.
  if(WIN32 OR APPLE)
    set(MUC_CROSS_TARGET linux)
  else()
    set(MUC_CROSS_TARGET windows)
  endif()
  add_test(NAME cli_target_build_cross_rejected
    COMMAND muc --target ${MUC_CROSS_TARGET} build
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/minimal.mu"
            -o "${CMAKE_CURRENT_BINARY_DIR}/tests/cross_target${CMAKE_EXECUTABLE_SUFFIX}")
  set_tests_properties(cli_target_build_cross_rejected PROPERTIES WILL_FAIL TRUE)
  set(MUC_RELEASE_SMOKE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/regression/cases/advanced.mu")
  set(MUC_RELEASE_SMOKE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/advanced_release${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_release_advanced
    COMMAND muc build "${MUC_RELEASE_SMOKE}" -o "${MUC_RELEASE_SMOKE_EXE}" --release
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_OPT_FIXTURE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/opt_locals.mu")
  add_test(NAME cli_opt_o2_overrides_debug
    COMMAND muc --dump-llvm --debug -O2 "${MUC_OPT_FIXTURE}")
  set_tests_properties(cli_opt_o2_overrides_debug PROPERTIES
    FAIL_REGULAR_EXPRESSION "alloca i32")
  add_test(NAME cli_opt_o0_overrides_release_before
    COMMAND muc --dump-llvm --release -O0 "${MUC_OPT_FIXTURE}")
  set_tests_properties(cli_opt_o0_overrides_release_before PROPERTIES
    PASS_REGULAR_EXPRESSION "alloca i32")
  add_test(NAME cli_opt_o0_overrides_release_after
    COMMAND muc --dump-llvm -O0 --release "${MUC_OPT_FIXTURE}")
  set_tests_properties(cli_opt_o0_overrides_release_after PROPERTIES
    PASS_REGULAR_EXPRESSION "alloca i32")
  add_test(NAME cli_opt_invalid
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--dump-config;-O4"
      -DEXPECT_STATUS=2
      "-DEXPECT_REGEX=use -O0, -O1, -O2, or -O3"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  set(MUC_O3_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/advanced_o3${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_opt_o3_build_run
    COMMAND muc build "${MUC_RELEASE_SMOKE}" -o "${MUC_O3_EXE}"
            --release -O3 --run --cc "${CMAKE_C_COMPILER}")
  add_test(NAME cli_opt_forwarded_to_test
    COMMAND muc test "${CMAKE_CURRENT_SOURCE_DIR}/tests/muc_test" -j 1 -O2
            --cc "${CMAKE_C_COMPILER}")
  add_test(NAME cli_help_opt COMMAND muc --help)
  set_tests_properties(cli_help_opt PROPERTIES
    PASS_REGULAR_EXPRESSION "-O0.*-O1.*-O2.*-O3")
  add_test(NAME cli_dump_config_no_opt COMMAND muc --dump-config -O3)
  set_tests_properties(cli_dump_config_no_opt PROPERTIES
    PASS_REGULAR_EXPRESSION "is_debug_build"
    FAIL_REGULAR_EXPRESSION "opt_level|opt =")

  set(MUC_MINIMAL "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/minimal.mu")
  add_test(NAME cli_check_minimal COMMAND muc --check "${MUC_MINIMAL}")
  set_tests_properties(cli_check_minimal PROPERTIES
    PASS_REGULAR_EXPRESSION "ok: .* functions")

  # Single-source commands reject extra operands instead of silently checking only the
  # first file (the `build` command already reported a usage error).
  add_test(NAME cli_check_extra_source_rejected
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--check;${MUC_MINIMAL};${MUC_MINIMAL}"
      -DEXPECT_STATUS=2
      "-DEXPECT_REGEX=--check accepts one source file"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  add_test(NAME cli_dump_hir_extra_source_rejected
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--dump-hir;${MUC_MINIMAL};${MUC_MINIMAL}"
      -DEXPECT_STATUS=2
      "-DEXPECT_REGEX=--dump-hir accepts one source file"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  add_test(NAME cli_dump_tokens_extra_source_rejected
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--dump-tokens;${MUC_MINIMAL};${MUC_MINIMAL}"
      -DEXPECT_STATUS=2
      "-DEXPECT_REGEX=--dump-tokens accepts one source file"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  # A filter that matches no test reports the filter, not a missing corpus directory.
  add_test(NAME cli_test_filter_no_match
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=test;${CMAKE_CURRENT_SOURCE_DIR}/tests/muc_test;--filter;zzz_nomatch"
      -DEXPECT_STATUS=1
      "-DEXPECT_REGEX=no tests matched filter 'zzz_nomatch'"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  add_test(NAME cli_value_options_space_form
    COMMAND muc --check --eh none --bounds off --null off --overflow off "${MUC_MINIMAL}")
  set_tests_properties(cli_value_options_space_form PROPERTIES
    PASS_REGULAR_EXPRESSION "ok: ")
  add_test(NAME cli_check_unknown_option_rejected
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--check;--jobs;4;${MUC_MINIMAL}"
      -DEXPECT_STATUS=2
      "-DEXPECT_REGEX=unknown option '--jobs'"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  add_test(NAME cli_list_tests_unknown_filter_rejected
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DARGS=--list-tests;--filter=zzz;${MUC_MINIMAL}"
      -DEXPECT_STATUS=2
      "-DEXPECT_REGEX=unknown option '--filter=zzz'"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_reject.cmake")
  add_test(NAME cli_build_cc_equals_form
    COMMAND muc build "${MUC_MINIMAL}"
            -o "${CMAKE_CURRENT_BINARY_DIR}/tests/minimal_cc_equals${CMAKE_EXECUTABLE_SUFFIX}"
            "--cc=${CMAKE_C_COMPILER}")
  set_tests_properties(cli_build_cc_equals_form PROPERTIES
    PASS_REGULAR_EXPRESSION "ok: ")

  # The prelude core compiles eagerly when it is the entry unit; keep every body checked.
  set(MUC_PRELUDE "${CMAKE_CURRENT_SOURCE_DIR}/libs/std/core/string.mu")
  add_test(NAME cli_check_prelude COMMAND muc --check -I "${CMAKE_CURRENT_SOURCE_DIR}/libs/std" "${MUC_PRELUDE}")
  set_tests_properties(cli_check_prelude PROPERTIES
    PASS_REGULAR_EXPRESSION "ok: .* functions")
  set(MUC_PRELUDE_UTILS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/prelude_utils.mu")
  add_test(NAME cli_check_prelude_utils COMMAND muc --check "${MUC_PRELUDE_UTILS}")
  set_tests_properties(cli_check_prelude_utils PROPERTIES
    PASS_REGULAR_EXPRESSION "ok: .* functions")

  set(MUC_WARNING "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/warning_directive.mu")
  add_test(NAME cli_warning_directive COMMAND muc --check "${MUC_WARNING}")
  set_tests_properties(cli_warning_directive PROPERTIES
    PASS_REGULAR_EXPRESSION "warning\\[W_DIRECTIVE_WARNING\\]")
  add_test(NAME cli_hint_directive COMMAND muc --check "${MUC_WARNING}")
  set_tests_properties(cli_hint_directive PROPERTIES
    PASS_REGULAR_EXPRESSION "note\\[N_DIRECTIVE_HINT\\]")
  add_test(NAME cli_dump_tokens COMMAND muc --dump-tokens "${MUC_MINIMAL}")
  set_tests_properties(cli_dump_tokens PROPERTIES
    PASS_REGULAR_EXPRESSION "'int'")
  add_test(NAME cli_dump_hir COMMAND muc --dump-hir "${MUC_MINIMAL}")
  set_tests_properties(cli_dump_hir PROPERTIES
    PASS_REGULAR_EXPRESSION "fn main\\(\\) -> int")
  add_test(NAME cli_verify_hir COMMAND muc --verify-hir "${MUC_MINIMAL}")
  set_tests_properties(cli_verify_hir PROPERTIES
    PASS_REGULAR_EXPRESSION "HIR verified")
  add_test(NAME cli_dump_mir COMMAND muc --dump-mir "${MUC_MINIMAL}")
  set_tests_properties(cli_dump_mir PROPERTIES
    PASS_REGULAR_EXPRESSION "fn main\\(\\) -> int")
  add_test(NAME cli_verify_mir COMMAND muc --verify-mir "${MUC_MINIMAL}")
  set_tests_properties(cli_verify_mir PROPERTIES
    PASS_REGULAR_EXPRESSION "MIR verified")
  add_test(NAME cli_dump_llvm COMMAND muc --dump-llvm "${MUC_MINIMAL}")
  set_tests_properties(cli_dump_llvm PROPERTIES
    PASS_REGULAR_EXPRESSION "define i32 @main")
  add_test(NAME cli_dump_llvm_debug COMMAND muc --dump-llvm --release -O0 -g "${MUC_MINIMAL}")
  set_tests_properties(cli_dump_llvm_debug PROPERTIES
    PASS_REGULAR_EXPRESSION "!DICompileUnit")
  set(MUC_DEBUG_FIXTURE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/debug_info.mu")
  add_test(NAME cli_debug_ir
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DENTRY=${MUC_DEBUG_FIXTURE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_debug_ir.cmake")
  set(MUC_DEBUG_ENUM_FIXTURE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/debug_enum.mu")
  add_test(NAME cli_debug_enum_o1
    COMMAND ${CMAKE_COMMAND}
      -DMUC=$<TARGET_FILE:muc>
      "-DENTRY=${MUC_DEBUG_ENUM_FIXTURE}"
      "-DEXE=${CMAKE_CURRENT_BINARY_DIR}/tests/debug_enum${CMAKE_EXECUTABLE_SUFFIX}"
      "-DCC=${CMAKE_C_COMPILER}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_debug_enum.cmake")
  find_program(MUC_LLVM_DWARFDUMP NAMES llvm-dwarfdump llvm-dwarfdump-${LLVM_VERSION_MAJOR}
    HINTS "${LLVM_TOOLS_BINARY_DIR}")
  if(MUC_LLVM_DWARFDUMP)
    set(MUC_DEBUG_FIXTURE_EXE
        "${CMAKE_CURRENT_BINARY_DIR}/tests/debug_info${CMAKE_EXECUTABLE_SUFFIX}")
    add_test(NAME cli_debug_dwarf
      COMMAND ${CMAKE_COMMAND}
        -DMUC=$<TARGET_FILE:muc>
        "-DENTRY=${MUC_DEBUG_FIXTURE}"
        "-DEXE=${MUC_DEBUG_FIXTURE_EXE}"
        "-DDWARFDUMP=${MUC_LLVM_DWARFDUMP}"
        "-DCC=${CMAKE_C_COMPILER}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_dwarf_check.cmake")
  endif()
  set(MUC_MINIMAL_G_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/minimal_g${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_minimal_g
    COMMAND muc build "${MUC_MINIMAL}" -o "${MUC_MINIMAL_G_EXE}" -g --run
            --cc "${CMAKE_C_COMPILER}")

  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests")
  set(MUC_TEST_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/minimal${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run
    COMMAND muc build "${MUC_MINIMAL}" -o "${MUC_TEST_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  # Links the embedded exception runtime even before codegen emits unwind IR.
  set(MUC_EH_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/minimal_eh${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_eh_unwind
    COMMAND muc build "${MUC_MINIMAL}" -o "${MUC_EH_EXE}" --eh=unwind --run
            --cc "${CMAKE_C_COMPILER}")

  # Phase 2 acceptance: the table-driven MIR lowers and verifies even though codegen does
  # not emit invoke/landingpad yet.
  set(MUC_EH_TRY "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/try_catch.mu")
  add_test(NAME cli_verify_mir_eh_unwind
    COMMAND muc --verify-mir "${MUC_EH_TRY}" --eh=unwind)
  set(MUC_EH_RELEASE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/try_catch_eh_release${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_eh_unwind_release
    COMMAND muc build "${MUC_EH_TRY}" -o "${MUC_EH_RELEASE_EXE}" --release
            --eh=unwind --run --cc "${CMAKE_C_COMPILER}")
  # The fixture uses throw/try; --eh=none must reject it with E_EH_DISABLED.
  add_test(NAME cli_eh_none_rejects_throw
    COMMAND muc --check "${MUC_EH_TRY}" --eh=none)
  set_tests_properties(cli_eh_none_rejects_throw PROPERTIES WILL_FAIL TRUE)

  set(MUC_PARA "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/para_expr.mu")
  set(MUC_PARA_ST_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/para_single${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_single_thread_rejects_para
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs" --single-thread
            build "${MUC_PARA}" -o "${MUC_PARA_ST_EXE}" --cc "${CMAKE_C_COMPILER}")
  set_tests_properties(cli_single_thread_rejects_para PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_release_single_thread
    COMMAND muc --release --single-thread --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/check_profile.mu")
  add_test(NAME cli_run_local_exit_status
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DENTRY=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/exit_status.mu"
            "-DCC=${CMAKE_C_COMPILER}" "-DEXT=${CMAKE_EXECUTABLE_SUFFIX}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_local_exit.cmake")
  add_test(NAME cli_shell_quote_is_literal
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DENTRY=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/minimal.mu"
            "-DCC=${CMAKE_C_COMPILER}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_shell_quote.cmake")
  add_test(NAME cli_build_output_safety
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DCC=${CMAKE_C_COMPILER}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_build_safety"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_build_safety.cmake")
  add_test(NAME cli_config_define_validation
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_config.cmake")
  add_test(NAME cli_test_runner_behavior
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DCC=${CMAKE_C_COMPILER}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_test_runner"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_test_runner.cmake")
  add_test(NAME cli_compiler_boundaries
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DCC=${CMAKE_C_COMPILER}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_boundaries"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_boundaries.cmake")
  add_test(NAME cli_visibility_boundaries
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_visibility"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_cli_visibility.cmake")

  add_test(NAME cli_muc_test
    COMMAND muc test "${CMAKE_CURRENT_SOURCE_DIR}/tests/muc_test" -j 2
            --cc "${CMAKE_C_COMPILER}")
  add_test(NAME cli_muc_test_reports_failure
    COMMAND "${CMAKE_COMMAND}" "-DMUC=$<TARGET_FILE:muc>"
            "-DCC=${CMAKE_C_COMPILER}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/muc_test_failure"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_muc_test_failure.cmake")

  set(MUC_LOOP "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/loop.mu")
  set(MUC_LOOP_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/loop${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_loop
    COMMAND muc build "${MUC_LOOP}" -o "${MUC_LOOP_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_CASTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/casts.mu")
  set(MUC_CASTS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/casts${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_casts
    COMMAND muc build "${MUC_CASTS}" -o "${MUC_CASTS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_FOR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/for.mu")
  set(MUC_FOR_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/for${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_for
    COMMAND muc build "${MUC_FOR}" -o "${MUC_FOR_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_ARRAYS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/arrays.mu")
  set(MUC_ARRAYS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/arrays${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_arrays
    COMMAND muc build "${MUC_ARRAYS}" -o "${MUC_ARRAYS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_SIZE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/size.mu")
  set(MUC_SIZE_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/size${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_sizeof
    COMMAND muc build "${MUC_SIZE}" -o "${MUC_SIZE_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_POINTER "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/pointer.mu")
  set(MUC_POINTER_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/pointer${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_pointer
    COMMAND muc build "${MUC_POINTER}" -o "${MUC_POINTER_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  # Null dereference must terminate at the runtime guard; the driver propagates the failure.
  set(MUC_NULL "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/null_deref.mu")
  set(MUC_NULL_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/null_deref${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_null_deref_aborts
    COMMAND muc build "${MUC_NULL}" -o "${MUC_NULL_EXE}" --run --cc "${CMAKE_C_COMPILER}")
  set_tests_properties(cli_null_deref_aborts PROPERTIES WILL_FAIL TRUE)

  set(MUC_STRUCT "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/struct.mu")
  set(MUC_STRUCT_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/struct${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_struct
    COMMAND muc build "${MUC_STRUCT}" -o "${MUC_STRUCT_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_EMPTY_STRUCT "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/empty_struct.mu")
  set(MUC_EMPTY_STRUCT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/empty_struct${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_empty_struct
    COMMAND muc build "${MUC_EMPTY_STRUCT}" -o "${MUC_EMPTY_STRUCT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_ENUM "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/enum.mu")
  set(MUC_ENUM_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/enum${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_enum
    COMMAND muc build "${MUC_ENUM}" -o "${MUC_ENUM_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match.mu")
  set(MUC_MATCH_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/match${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match
    COMMAND muc build "${MUC_MATCH}" -o "${MUC_MATCH_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_METHOD "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/method.mu")
  set(MUC_METHOD_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/method${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_method
    COMMAND muc build "${MUC_METHOD}" -o "${MUC_METHOD_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_METHOD "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method.mu")
  set(MUC_STATIC_METHOD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_method${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_method
    COMMAND muc build "${MUC_STATIC_METHOD}" -o "${MUC_STATIC_METHOD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_OPERATOR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator.mu")
  set(MUC_STATIC_OPERATOR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_operator${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_operator
    COMMAND muc build "${MUC_STATIC_OPERATOR}" -o "${MUC_STATIC_OPERATOR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE_MEMBERS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_members.mu")
  set(MUC_STATIC_INTERFACE_MEMBERS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface_members${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface_members
    COMMAND muc build "${MUC_STATIC_INTERFACE_MEMBERS}" -o
            "${MUC_STATIC_INTERFACE_MEMBERS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE_INHERIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_inherit.mu")
  set(MUC_STATIC_INTERFACE_INHERIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface_inherit${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface_inherit
    COMMAND muc build "${MUC_STATIC_INTERFACE_INHERIT}" -o
            "${MUC_STATIC_INTERFACE_INHERIT_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE_INHERIT_OP
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_inherit_op.mu")
  set(MUC_STATIC_INTERFACE_INHERIT_OP_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface_inherit_op${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface_inherit_op
    COMMAND muc build "${MUC_STATIC_INTERFACE_INHERIT_OP}" -o
            "${MUC_STATIC_INTERFACE_INHERIT_OP_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_operator_overloads.mu")
  set(MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface_operator_overloads${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface_operator_overloads
    COMMAND muc build "${MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS}" -o
            "${MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS_INHERIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_operator_overloads_inherit.mu")
  set(MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS_INHERIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface_operator_overloads_inherit${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface_operator_overloads_inherit
    COMMAND muc build "${MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS_INHERIT}" -o
            "${MUC_STATIC_INTERFACE_OPERATOR_OVERLOADS_INHERIT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CTOR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ctor.mu")
  set(MUC_CTOR_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/ctor${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ctor
    COMMAND muc build "${MUC_CTOR}" -o "${MUC_CTOR_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_FORIN "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/forin.mu")
  set(MUC_FORIN_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/forin${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_forin
    COMMAND muc build "${MUC_FORIN}" -o "${MUC_FORIN_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_VIS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/visibility.mu")
  set(MUC_VIS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/visibility${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_visibility
    COMMAND muc build "${MUC_VIS}" -o "${MUC_VIS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_PTRACCESS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ptraccess.mu")
  set(MUC_PTRACCESS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/ptraccess${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ptraccess
    COMMAND muc build "${MUC_PTRACCESS}" -o "${MUC_PTRACCESS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_DEREFASSIGN "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/derefassign.mu")
  set(MUC_DEREFASSIGN_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/derefassign${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_derefassign
    COMMAND muc build "${MUC_DEREFASSIGN}" -o "${MUC_DEREFASSIGN_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_PTRARITH "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ptrarith.mu")
  set(MUC_PTRARITH_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/ptrarith${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ptrarith
    COMMAND muc build "${MUC_PTRARITH}" -o "${MUC_PTRARITH_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_DIRECTIVES "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/directives.mu")
  set(MUC_DIRECTIVES_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/directives${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_directives
    COMMAND muc build "${MUC_DIRECTIVES}" -o "${MUC_DIRECTIVES_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_DEFINE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/define.mu")
  set(MUC_DEFINE_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/define${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_define
    COMMAND muc --define FEATURE build "${MUC_DEFINE}" -o "${MUC_DEFINE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_dump_config COMMAND muc --define LEVEL=3 --dump-config)
  set_tests_properties(cli_dump_config PROPERTIES
    PASS_REGULAR_EXPRESSION "define.LEVEL = \"3\"")

  set(MUC_UNITS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/main.mu")
  set(MUC_UNITS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/units${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_units
    COMMAND muc build "${MUC_UNITS}" -o "${MUC_UNITS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_UNITS_VIS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units_vis/main.mu")
  set(MUC_UNITS_VIS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/units_vis${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_units_visibility
    COMMAND muc build "${MUC_UNITS_VIS}" -o "${MUC_UNITS_VIS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_UNION "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/union.mu")
  set(MUC_UNION_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/union${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_union
    COMMAND muc build "${MUC_UNION}" -o "${MUC_UNION_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAYOUT "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/layout.mu")
  set(MUC_LAYOUT_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/layout${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_layout
    COMMAND muc build "${MUC_LAYOUT}" -o "${MUC_LAYOUT_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_VARIANT "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/variant.mu")
  set(MUC_VARIANT_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/variant${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_variant
    COMMAND muc build "${MUC_VARIANT}" -o "${MUC_VARIANT_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_CONDITIONAL "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/conditional.mu")
  set(MUC_CONDITIONAL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/conditional${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_conditional
    COMMAND muc build "${MUC_CONDITIONAL}" -o "${MUC_CONDITIONAL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_VARMATCH "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/varmatch.mu")
  set(MUC_VARMATCH_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/varmatch${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_variant_match
    COMMAND muc build "${MUC_VARMATCH}" -o "${MUC_VARMATCH_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CLASS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/class.mu")
  set(MUC_CLASS_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/class${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_class
    COMMAND muc build "${MUC_CLASS}" -o "${MUC_CLASS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_CLASS_RC "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/class_rc.mu")
  set(MUC_CLASS_RC_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/class_rc${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_class_rc
    COMMAND muc build "${MUC_CLASS_RC}" -o "${MUC_CLASS_RC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CLASS_DTOR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/class_dtor.mu")
  set(MUC_CLASS_DTOR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/class_dtor${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_class_dtor
    COMMAND muc build "${MUC_CLASS_DTOR}" -o "${MUC_CLASS_DTOR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_INCDEC "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/incdec.mu")
  set(MUC_INCDEC_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/incdec${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_incdec
    COMMAND muc build "${MUC_INCDEC}" -o "${MUC_INCDEC_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface.mu")
  set(MUC_INTERFACE_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/interface${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface
    COMMAND muc build "${MUC_INTERFACE}" -o "${MUC_INTERFACE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic.mu")
  set(MUC_DYNAMIC_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic
    COMMAND muc build "${MUC_DYNAMIC}" -o "${MUC_DYNAMIC_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_RC "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_rc.mu")
  set(MUC_DYNAMIC_RC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_rc${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_rc
    COMMAND muc build "${MUC_DYNAMIC_RC}" -o "${MUC_DYNAMIC_RC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_TRY "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/try_catch.mu")
  set(MUC_TRY_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/try_catch${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_try_catch
    COMMAND muc build "${MUC_TRY}" -o "${MUC_TRY_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_SAFETY "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/safety_errors.mu")
  set(MUC_SAFETY_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/safety_errors${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_safety_errors
    COMMAND muc build "${MUC_SAFETY}" -o "${MUC_SAFETY_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FOR_REF "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/for_ref.mu")
  set(MUC_FOR_REF_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/for_ref${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_for_ref
    COMMAND muc build "${MUC_FOR_REF}" -o "${MUC_FOR_REF_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IFACE_CATCH
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_catch.mu")
  set(MUC_IFACE_CATCH_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_catch${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_catch
    COMMAND muc build "${MUC_IFACE_CATCH}" -o "${MUC_IFACE_CATCH_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_CAST
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_cast.mu")
  set(MUC_DYNAMIC_CAST_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_cast${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_cast
    COMMAND muc build "${MUC_DYNAMIC_CAST}" -o "${MUC_DYNAMIC_CAST_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_OPTION "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/option_result.mu")
  set(MUC_OPTION_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/option_result${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_option_result
    COMMAND muc build "${MUC_OPTION}" -o "${MUC_OPTION_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string.mu")
  set(MUC_STRING_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/string${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string
    COMMAND muc build "${MUC_STRING}" -o "${MUC_STRING_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXTERN "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extern.mu")
  set(MUC_EXTERN_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/extern${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extern
    COMMAND muc build "${MUC_EXTERN}" -o "${MUC_EXTERN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXTERN_VAR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extern_var.mu")
  set(MUC_EXTERN_VAR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extern_var${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extern_var
    COMMAND ${CMAKE_COMMAND}
            -DMUC=$<TARGET_FILE:muc>
            -DCC=${CMAKE_C_COMPILER}
            -DSOURCE=${MUC_EXTERN_VAR}
            -DHELPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/extern_var.c
            -DOUTPUT=${MUC_EXTERN_VAR_EXE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/run_abi_test.cmake)

  set(MUC_EXPORT "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/export.mu")
  set(MUC_EXPORT_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/export${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_export
    COMMAND muc build "${MUC_EXPORT}" -o "${MUC_EXPORT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_PARA "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/para.mu")
  set(MUC_PARA_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/para${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_para
    COMMAND muc build "${MUC_PARA}" -o "${MUC_PARA_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_METHOD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_method.mu")
  set(MUC_GENERIC_METHOD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_method${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_method
    COMMAND muc build "${MUC_GENERIC_METHOD}" -o "${MUC_GENERIC_METHOD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_ARRAY_LENGTH
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/array_length.mu")
  set(MUC_ARRAY_LENGTH_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/array_length${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_array_length
    COMMAND muc build "${MUC_ARRAY_LENGTH}" -o "${MUC_ARRAY_LENGTH_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_SELF "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/self.mu")
  set(MUC_SELF_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/self${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_self
    COMMAND muc build "${MUC_SELF}" -o "${MUC_SELF_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_CLASS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_class.mu")
  set(MUC_GENERIC_CLASS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_class${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_class
    COMMAND muc build "${MUC_GENERIC_CLASS}" -o "${MUC_GENERIC_CLASS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRUCT_DTOR
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/struct_dtor.mu")
  set(MUC_STRUCT_DTOR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/struct_dtor${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_struct_dtor
    COMMAND muc build "${MUC_STRUCT_DTOR}" -o "${MUC_STRUCT_DTOR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRUCT_LIFECYCLE_HOOKS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/struct_lifecycle_hooks.mu")
  set(MUC_STRUCT_LIFECYCLE_HOOKS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/struct_lifecycle_hooks${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_struct_lifecycle_hooks
    COMMAND muc build "${MUC_STRUCT_LIFECYCLE_HOOKS}" -o "${MUC_STRUCT_LIFECYCLE_HOOKS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_OPERATOR_OVERLOAD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/operator_overload.mu")
  set(MUC_OPERATOR_OVERLOAD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/operator_overload${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_operator_overload
    COMMAND muc build "${MUC_OPERATOR_OVERLOAD}" -o "${MUC_OPERATOR_OVERLOAD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_WEAK_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_weak_capture.mu")
  set(MUC_LAMBDA_WEAK_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_weak_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_weak_capture
    COMMAND muc build "${MUC_LAMBDA_WEAK_CAPTURE}" -o "${MUC_LAMBDA_WEAK_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_WEAK_FIELD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/weak_field.mu")
  set(MUC_WEAK_FIELD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/weak_field${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_weak_field
    COMMAND muc build "${MUC_WEAK_FIELD}" -o "${MUC_WEAK_FIELD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_REF_PARAMS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_params.mu")
  set(MUC_REF_PARAMS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ref_params${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ref_params
    COMMAND muc build "${MUC_REF_PARAMS}" -o "${MUC_REF_PARAMS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_REF_RETURN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_return.mu")
  set(MUC_REF_RETURN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ref_return${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ref_return
    COMMAND muc build "${MUC_REF_RETURN}" -o "${MUC_REF_RETURN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_REF_LVALUE_WRITE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_lvalue_write.mu")
  set(MUC_REF_LVALUE_WRITE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ref_lvalue_write${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ref_lvalue_write
    COMMAND muc build "${MUC_REF_LVALUE_WRITE}" -o "${MUC_REF_LVALUE_WRITE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MOVED_FROM
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/moved_from.mu")
  set(MUC_MOVED_FROM_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/moved_from${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_moved_from
    COMMAND muc build "${MUC_MOVED_FROM}" -o "${MUC_MOVED_FROM_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_PARTIAL_MOVE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/partial_move.mu")
  set(MUC_PARTIAL_MOVE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/partial_move${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_partial_move
    COMMAND muc build "${MUC_PARTIAL_MOVE}" -o "${MUC_PARTIAL_MOVE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_ZERO
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_zero.mu")
  set(MUC_GENERIC_ZERO_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_zero${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_zero
    COMMAND muc build "${MUC_GENERIC_ZERO}" -o "${MUC_GENERIC_ZERO_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CLASS_MOVE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/class_move.mu")
  set(MUC_CLASS_MOVE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/class_move${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_class_move
    COMMAND muc build "${MUC_CLASS_MOVE}" -o "${MUC_CLASS_MOVE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_REF
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_ref.mu")
  set(MUC_GENERIC_REF_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_ref${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_ref
    COMMAND muc build "${MUC_GENERIC_REF}" -o "${MUC_GENERIC_REF_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_INTERFACE_REF
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_ref.mu")
  set(MUC_INTERFACE_REF_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_ref${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_ref
    COMMAND muc build "${MUC_INTERFACE_REF}" -o "${MUC_INTERFACE_REF_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_INTERFACE_REF_RETURN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_ref_return.mu")
  set(MUC_INTERFACE_REF_RETURN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_ref_return${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_ref_return
    COMMAND muc build "${MUC_INTERFACE_REF_RETURN}" -o "${MUC_INTERFACE_REF_RETURN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_REF_RETURN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_ref_return.mu")
  set(MUC_GENERIC_REF_RETURN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_ref_return${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_ref_return
    COMMAND muc build "${MUC_GENERIC_REF_RETURN}" -o "${MUC_GENERIC_REF_RETURN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_REF_COMPOUND
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_compound.mu")
  set(MUC_REF_COMPOUND_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ref_compound${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ref_compound
    COMMAND muc build "${MUC_REF_COMPOUND}" -o "${MUC_REF_COMPOUND_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_REF_FIELD_WRITE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_field_write.mu")
  set(MUC_REF_FIELD_WRITE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ref_field_write${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ref_field_write
    COMMAND muc build "${MUC_REF_FIELD_WRITE}" -o "${MUC_REF_FIELD_WRITE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MOVED_ELEMENT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/moved_element.mu")
  set(MUC_MOVED_ELEMENT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/moved_element${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_moved_element
    COMMAND muc build "${MUC_MOVED_ELEMENT}" -o "${MUC_MOVED_ELEMENT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_INTERFACE_INDEX
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_index.mu")
  set(MUC_INTERFACE_INDEX_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_index${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_index
    COMMAND muc build "${MUC_INTERFACE_INDEX}" -o "${MUC_INTERFACE_INDEX_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_INTERFACE_ARRAY
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_interface_array.mu")
  set(MUC_DYNAMIC_INTERFACE_ARRAY_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_interface_array${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_interface_array
    COMMAND muc build "${MUC_DYNAMIC_INTERFACE_ARRAY}" -o "${MUC_DYNAMIC_INTERFACE_ARRAY_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CONTAINER_FORIN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/container_forin.mu")
  set(MUC_CONTAINER_FORIN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/container_forin${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_container_forin
    COMMAND muc build "${MUC_CONTAINER_FORIN}" -o "${MUC_CONTAINER_FORIN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_ARRAY_LITERAL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_array_literal.mu")
  set(MUC_DYNAMIC_ARRAY_LITERAL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_array_literal${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_array_literal
    COMMAND muc build "${MUC_DYNAMIC_ARRAY_LITERAL}" -o "${MUC_DYNAMIC_ARRAY_LITERAL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CURSOR_FORIN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/cursor_forin.mu")
  set(MUC_CURSOR_FORIN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/cursor_forin${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_cursor_forin
    COMMAND muc build "${MUC_CURSOR_FORIN}" -o "${MUC_CURSOR_FORIN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_PREDICATES
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/predicates.mu")
  set(MUC_PREDICATES_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/predicates${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_predicates
    COMMAND muc build "${MUC_PREDICATES}" -o "${MUC_PREDICATES_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_MULTIDIM
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_multidim.mu")
  set(MUC_STATIC_MULTIDIM_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_multidim${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_multidim
    COMMAND muc build "${MUC_STATIC_MULTIDIM}" -o "${MUC_STATIC_MULTIDIM_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MULTI_INDEX_OPERATOR
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/multi_index_operator.mu")
  set(MUC_MULTI_INDEX_OPERATOR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/multi_index_operator${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_multi_index_operator
    COMMAND muc build "${MUC_MULTI_INDEX_OPERATOR}" -o "${MUC_MULTI_INDEX_OPERATOR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_NOCOPY_NOMOVE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/nocopy_nomove.mu")
  set(MUC_NOCOPY_NOMOVE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/nocopy_nomove${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_nocopy_nomove
    COMMAND muc build "${MUC_NOCOPY_NOMOVE}" -o "${MUC_NOCOPY_NOMOVE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_UNIT_CONSTANTS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/unit_constants.mu")
  set(MUC_UNIT_CONSTANTS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/unit_constants${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_unit_constants
    COMMAND muc build "${MUC_UNIT_CONSTANTS}" -o "${MUC_UNIT_CONSTANTS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_UNIT_VARIABLES
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/unit_variables.mu")
  set(MUC_UNIT_VARIABLES_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/unit_variables${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_unit_variables
    COMMAND muc build "${MUC_UNIT_VARIABLES}" -o "${MUC_UNIT_VARIABLES_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_VARIANT_PAYLOAD_REF
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/variant_payload_ref.mu")
  set(MUC_VARIANT_PAYLOAD_REF_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/variant_payload_ref${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_variant_payload_ref
    COMMAND muc build "${MUC_VARIANT_PAYLOAD_REF}" -o "${MUC_VARIANT_PAYLOAD_REF_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_RANGE_FORIN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/range_forin.mu")
  set(MUC_RANGE_FORIN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/range_forin${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_range_forin
    COMMAND muc build "${MUC_RANGE_FORIN}" -o "${MUC_RANGE_FORIN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_ULONG_FORMAT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ulong_string_format.mu")
  set(MUC_ULONG_FORMAT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ulong_string_format${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ulong_string_format
    COMMAND muc build "${MUC_ULONG_FORMAT}" -o "${MUC_ULONG_FORMAT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXTEND_CONFORMANCE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_conformance.mu")
  set(MUC_EXTEND_CONFORMANCE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_conformance${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_conformance
    COMMAND muc build "${MUC_EXTEND_CONFORMANCE}" -o "${MUC_EXTEND_CONFORMANCE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_INTERFACE_NULL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_null.mu")
  set(MUC_INTERFACE_NULL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_null${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_null
    COMMAND muc build "${MUC_INTERFACE_NULL}" -o "${MUC_INTERFACE_NULL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH_NULL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match_null.mu")
  set(MUC_MATCH_NULL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/match_null${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match_null
    COMMAND muc build "${MUC_MATCH_NULL}" -o "${MUC_MATCH_NULL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_PREFIXES
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_prefixes.mu")
  set(MUC_STRING_PREFIXES_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_prefixes${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_prefixes
    COMMAND muc build "${MUC_STRING_PREFIXES}" -o "${MUC_STRING_PREFIXES_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_QUALIFIED_NAMES
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/main.mu")
  set(MUC_QUALIFIED_NAMES_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/qualified_names${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_qualified_names
    COMMAND muc build "${MUC_QUALIFIED_NAMES}" -o "${MUC_QUALIFIED_NAMES_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_private_unit_rejected
    COMMAND muc --check "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/gates/use_priv.mu")
  set_tests_properties(cli_check_private_unit_rejected PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_this
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_this.mu")
  set_tests_properties(cli_check_static_method_this PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_const
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_const.mu")
  set_tests_properties(cli_check_static_method_const PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_field
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_field.mu")
  set_tests_properties(cli_check_static_method_field PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_duplicate
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_duplicate.mu")
  set_tests_properties(cli_check_static_method_duplicate PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_extension
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_extension.mu")
  set_tests_properties(cli_check_static_method_extension PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_ctor
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_ctor.mu")
  set_tests_properties(cli_check_static_method_ctor PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_operator
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_operator.mu")
  set_tests_properties(cli_check_static_method_operator PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_method_type_param
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_method_type_param.mu")

  add_test(NAME cli_check_static_operator_no_self
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator_no_self.mu")
  set_tests_properties(cli_check_static_operator_no_self PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_operator_class_eq
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator_class_eq.mu")
  set_tests_properties(cli_check_static_operator_class_eq PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_operator_unary
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator_unary.mu")
  set_tests_properties(cli_check_static_operator_unary PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_operator_compound
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator_compound.mu")
  set_tests_properties(cli_check_static_operator_compound PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_operator_ambiguous
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator_ambiguous.mu")
  set_tests_properties(cli_check_static_operator_ambiguous PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_operator_interface
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_operator_interface.mu")
  set_tests_properties(cli_check_static_operator_interface PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_member_binary_rejected
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/member_binary_rejected.mu")
  set_tests_properties(cli_check_member_binary_rejected PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_interface_binary_rejected
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_binary_rejected.mu")
  set_tests_properties(cli_check_interface_binary_rejected PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_interface_missing
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_missing.mu")
  set_tests_properties(cli_check_static_interface_missing PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_interface_dynamic
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_dynamic.mu")
  set_tests_properties(cli_check_static_interface_dynamic PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_interface_no_self
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_no_self.mu")
  set_tests_properties(cli_check_static_interface_no_self PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_interface_default_body
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_default_body.mu")

  add_test(NAME cli_check_static_interface_overload
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_redeclare.mu")
  set_tests_properties(cli_check_static_interface_overload PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_static_interface_operator_overloads_missing
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_operator_overloads_missing.mu")
  set_tests_properties(cli_check_static_interface_operator_overloads_missing
                       PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_internal_unit_cross_library_rejected
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/gates/use_internal_cross_library.mu")
  set_tests_properties(cli_check_internal_unit_cross_library_rejected
                       PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_para_capture_not_sendable
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/para_capture_not_sendable.mu")
  set_tests_properties(cli_check_para_capture_not_sendable PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_para_capture_this
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/para_capture_this.mu")
  set_tests_properties(cli_check_para_capture_this PROPERTIES WILL_FAIL TRUE)

  if(WIN32 OR (UNIX AND NOT APPLE))
    # Windows x64 and SysV x86_64 integer aggregate coercion are implemented;
    # AAPCS64/macOS awaits validation.
    add_test(NAME cli_abi_c_structs
      COMMAND ${CMAKE_COMMAND}
              -DMUC=$<TARGET_FILE:muc>
              -DCC=${CMAKE_C_COMPILER}
              -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/abi_probe.mu
              -DHELPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/helper.c
              -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/tests/abi_probe${CMAKE_EXECUTABLE_SUFFIX}
              -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/run_abi_test.cmake)
  endif()

  if(UNIX AND NOT APPLE)
    # SysV x86_64 SSE/mixed aggregates. AAPCS64 HFA lowering is assembly-validated
    # but has no runtime runner yet.
    add_test(NAME cli_abi_float_structs
      COMMAND ${CMAKE_COMMAND}
              -DMUC=$<TARGET_FILE:muc>
              -DCC=${CMAKE_C_COMPILER}
              -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/float_probe.mu
              -DHELPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/float_helper.c
              -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/tests/float_probe${CMAKE_EXECUTABLE_SUFFIX}
              -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/abi/run_abi_test.cmake)
  endif()

  set(MUC_VARIANT_TAGCHECK
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/variant_payload_tagcheck.mu")
  set(MUC_VARIANT_TAGCHECK_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/variant_tagcheck${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_variant_tagcheck
    COMMAND muc build "${MUC_VARIANT_TAGCHECK}" -o "${MUC_VARIANT_TAGCHECK_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_qualified_requires_use
    COMMAND muc --check "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/no_use.mu")
  set_tests_properties(cli_check_qualified_requires_use PROPERTIES WILL_FAIL TRUE)

  set(MUC_QUALIFIED_CONST_GLOBAL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/qualified_const_global.mu")
  set(MUC_QUALIFIED_CONST_GLOBAL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/qualified_const_global${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_qualified_const_global
    COMMAND muc build "${MUC_QUALIFIED_CONST_GLOBAL}" -o "${MUC_QUALIFIED_CONST_GLOBAL_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_use_private_const
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/use_private_const.mu")
  set_tests_properties(cli_check_use_private_const PROPERTIES WILL_FAIL TRUE)

  set(MUC_QUALIFIED_SAME_NAME
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/qualified_same_name.mu")
  set(MUC_QUALIFIED_SAME_NAME_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/qualified_same_name${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_qualified_same_name
    COMMAND muc build "${MUC_QUALIFIED_SAME_NAME}" -o "${MUC_QUALIFIED_SAME_NAME_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_ambiguous_shared
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/ambiguous_shared.mu")
  set_tests_properties(cli_check_ambiguous_shared PROPERTIES WILL_FAIL TRUE)

  set(MUC_QUALIFIED_SAME_GLOBALS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/qualified_same_globals.mu")
  set(MUC_QUALIFIED_SAME_GLOBALS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/qualified_same_globals${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_qualified_same_globals
    COMMAND muc build "${MUC_QUALIFIED_SAME_GLOBALS}"
            -o "${MUC_QUALIFIED_SAME_GLOBALS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_ambiguous_globals
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units/ambiguous_globals.mu")
  set_tests_properties(cli_check_ambiguous_globals PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXTEND_METHOD_USE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ext_units/main.mu")
  set(MUC_EXTEND_METHOD_USE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_method_use${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_method_use
    COMMAND muc build "${MUC_EXTEND_METHOD_USE}" -o "${MUC_EXTEND_METHOD_USE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_extend_method_requires_use
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ext_units/no_use_ext.mu")
  set_tests_properties(cli_check_extend_method_requires_use PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_extend_method_not_visible
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ext_units/not_used.mu")
  set_tests_properties(cli_check_extend_method_not_visible PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_extend_method_not_conformance
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_method_not_conformance.mu")
  set_tests_properties(cli_check_extend_method_not_conformance PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXTEND_GENERIC_METHODS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_generic_methods.mu")
  set(MUC_EXTEND_GENERIC_METHODS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_generic_methods${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_generic_methods
    COMMAND muc build "${MUC_EXTEND_GENERIC_METHODS}"
            -o "${MUC_EXTEND_GENERIC_METHODS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_extend_generic_method_not_visible
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ext_units/not_used_generic.mu")
  set_tests_properties(cli_check_extend_generic_method_not_visible PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXTEND_GENERIC_TARGETS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_generic_targets.mu")
  set(MUC_EXTEND_GENERIC_TARGETS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_generic_targets${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_generic_targets
    COMMAND muc build "${MUC_EXTEND_GENERIC_TARGETS}"
            -o "${MUC_EXTEND_GENERIC_TARGETS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXTEND_GENERIC_TARGET_USE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/uge_units/main.mu")
  set(MUC_EXTEND_GENERIC_TARGET_USE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_generic_target_use${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_generic_target_use
    COMMAND muc build "${MUC_EXTEND_GENERIC_TARGET_USE}"
            -o "${MUC_EXTEND_GENERIC_TARGET_USE_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_extend_generic_target_requires_use
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/uge_units/not_used.mu")
  set_tests_properties(cli_check_extend_generic_target_requires_use PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_extend_generic_target_bad
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_generic_target_bad.mu")
  set_tests_properties(cli_check_extend_generic_target_bad PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_extend_generic_target_arity
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_generic_target_arity.mu")
  set_tests_properties(cli_check_extend_generic_target_arity PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_extend_generic_target_value_param
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_generic_target_value_param.mu")
  set_tests_properties(cli_check_extend_generic_target_value_param PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXTEND_SAME_NAME_USE_A
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/use_a.mu")
  set(MUC_EXTEND_SAME_NAME_USE_A_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_same_name_use_a${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_same_name_use_a
    COMMAND muc build "${MUC_EXTEND_SAME_NAME_USE_A}"
            -o "${MUC_EXTEND_SAME_NAME_USE_A_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXTEND_SAME_NAME_USE_B
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/use_b.mu")
  set(MUC_EXTEND_SAME_NAME_USE_B_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_same_name_use_b${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_same_name_use_b
    COMMAND muc build "${MUC_EXTEND_SAME_NAME_USE_B}"
            -o "${MUC_EXTEND_SAME_NAME_USE_B_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_extend_same_name_ambiguous
    COMMAND muc --check "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/both.mu")
  set_tests_properties(cli_check_extend_same_name_ambiguous PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_extend_same_name_same_unit
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/same_unit.mu")
  set_tests_properties(cli_check_extend_same_name_same_unit PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXTEND_SAME_NAME_GENERIC
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/use_generic.mu")
  set(MUC_EXTEND_SAME_NAME_GENERIC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_same_name_generic${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_same_name_generic
    COMMAND muc build "${MUC_EXTEND_SAME_NAME_GENERIC}"
            -o "${MUC_EXTEND_SAME_NAME_GENERIC_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_extend_same_name_generic_ambiguous
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/both_generic.mu")
  set_tests_properties(cli_check_extend_same_name_generic_ambiguous PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXTEND_SAME_NAME_BUILTIN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/opt_use.mu")
  set(MUC_EXTEND_SAME_NAME_BUILTIN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_same_name_builtin${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_same_name_builtin
    COMMAND muc build "${MUC_EXTEND_SAME_NAME_BUILTIN}"
            -o "${MUC_EXTEND_SAME_NAME_BUILTIN_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_extend_same_name_builtin_ambiguous
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/coex_units/opt_both.mu")
  set_tests_properties(cli_check_extend_same_name_builtin_ambiguous PROPERTIES WILL_FAIL TRUE)

  set(MUC_GENERIC_TYPE_NAMES
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_units/main.mu")
  set(MUC_GENERIC_TYPE_NAMES_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_type_names${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_type_names
    COMMAND muc build "${MUC_GENERIC_TYPE_NAMES}" -o "${MUC_GENERIC_TYPE_NAMES_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_generic_type_requires_use
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_units/no_use.mu")
  set_tests_properties(cli_check_generic_type_requires_use PROPERTIES WILL_FAIL TRUE)

  set(MUC_EXPLICIT_METHOD_TYPE_ARGS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/explicit_method_type_args.mu")
  set(MUC_EXPLICIT_METHOD_TYPE_ARGS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/explicit_method_type_args${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_explicit_method_type_args
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_EXPLICIT_METHOD_TYPE_ARGS}"
            -o "${MUC_EXPLICIT_METHOD_TYPE_ARGS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_explicit_method_type_args_not_generic
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/explicit_method_type_args_not_generic.mu")
  set_tests_properties(cli_check_explicit_method_type_args_not_generic PROPERTIES WILL_FAIL TRUE)

  set(MUC_VALUE_PARAMS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/value_params.mu")
  set(MUC_VALUE_PARAMS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/value_params${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_value_params
    COMMAND muc build "${MUC_VALUE_PARAMS}" -o "${MUC_VALUE_PARAMS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_value_param_runtime
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/value_param_runtime.mu")
  set_tests_properties(cli_check_value_param_runtime PROPERTIES WILL_FAIL TRUE)

  set(MUC_BUILTIN_ERRORS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/builtin_errors.mu")
  set(MUC_BUILTIN_ERRORS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/builtin_errors${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_builtin_errors
    COMMAND muc build "${MUC_BUILTIN_ERRORS}" -o "${MUC_BUILTIN_ERRORS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_ARITHMETIC_CHECKS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/arithmetic_checks.mu")
  set(MUC_ARITHMETIC_CHECKS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/arithmetic_checks${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_arithmetic_checks
    COMMAND muc build "${MUC_ARITHMETIC_CHECKS}" -o "${MUC_ARITHMETIC_CHECKS_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_FLOAT_TO_INT_CHECKS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/float_to_int_checks.mu")
  set(MUC_FLOAT_TO_INT_CHECKS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/float_to_int_checks${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_float_to_int_checks
    COMMAND muc build "${MUC_FLOAT_TO_INT_CHECKS}"
            -o "${MUC_FLOAT_TO_INT_CHECKS_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXPORT_FN_POINTER
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/export_fn_pointer.mu")
  set(MUC_EXPORT_FN_POINTER_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/export_fn_pointer${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_export_fn_pointer
    COMMAND muc build "${MUC_EXPORT_FN_POINTER}" -o "${MUC_EXPORT_FN_POINTER_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_move_dynamic_safe
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_dynamic_safe.mu")
  set_tests_properties(cli_check_move_dynamic_safe PROPERTIES WILL_FAIL TRUE)

  set(MUC_MOVE_DYNAMIC_UNSAFE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_dynamic_unsafe.mu")
  set(MUC_MOVE_DYNAMIC_UNSAFE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/move_dynamic_unsafe${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_move_dynamic_unsafe
    COMMAND muc build "${MUC_MOVE_DYNAMIC_UNSAFE}" -o "${MUC_MOVE_DYNAMIC_UNSAFE_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_ref_move_noreinit
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_move_noreinit.mu")
  set_tests_properties(cli_check_ref_move_noreinit PROPERTIES WILL_FAIL TRUE)

  set(MUC_REF_MOVE_REINIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ref_move_reinit.mu")
  set(MUC_REF_MOVE_REINIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ref_move_reinit${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ref_move_reinit
    COMMAND muc build "${MUC_REF_MOVE_REINIT}" -o "${MUC_REF_MOVE_REINIT_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_move_partial_path
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_partial_path.mu")
  set_tests_properties(cli_check_move_partial_path PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_move_param_moved
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_param_moved.mu")
  set_tests_properties(cli_check_move_param_moved PROPERTIES WILL_FAIL TRUE)

  set(MUC_MOVE_PARAM_REINIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_param_reinit.mu")
  set(MUC_MOVE_PARAM_REINIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/move_param_reinit${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_move_param_reinit
    COMMAND muc build "${MUC_MOVE_PARAM_REINIT}" -o "${MUC_MOVE_PARAM_REINIT_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_CONDITIONAL_MOVE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/conditional_move.mu")
  set(MUC_CONDITIONAL_MOVE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/conditional_move${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_conditional_move
    COMMAND muc build "${MUC_CONDITIONAL_MOVE}" -o "${MUC_CONDITIONAL_MOVE_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_move_ref_throws
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_ref_throws.mu")
  set_tests_properties(cli_check_move_ref_throws PROPERTIES WILL_FAIL TRUE)

  set(MUC_MOVE_REF_REINIT_ORDER
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_ref_reinit_order.mu")
  set(MUC_MOVE_REF_REINIT_ORDER_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/move_ref_reinit_order${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_move_ref_reinit_order
    COMMAND muc build "${MUC_MOVE_REF_REINIT_ORDER}"
            -o "${MUC_MOVE_REF_REINIT_ORDER_EXE}" --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_move_receiver
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/move_receiver.mu")
  set_tests_properties(cli_check_move_receiver PROPERTIES WILL_FAIL TRUE)

  set(MUC_CATCH_MOVE_REF
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/catch_move_ref.mu")
  set(MUC_CATCH_MOVE_REF_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/catch_move_ref${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_catch_move_ref
    COMMAND muc build "${MUC_CATCH_MOVE_REF}" -o "${MUC_CATCH_MOVE_REF_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_catch_move_ref_partial
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/catch_move_ref_partial.mu")
  set_tests_properties(cli_check_catch_move_ref_partial PROPERTIES WILL_FAIL TRUE)

  set(MUC_CONST_GENERICS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/const_generics.mu")
  set(MUC_CONST_GENERICS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/const_generics${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_const_generics
    COMMAND muc build "${MUC_CONST_GENERICS}" -o "${MUC_CONST_GENERICS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_SEALED_INTERFACE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/sealed_interface.mu")
  set(MUC_SEALED_INTERFACE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/sealed_interface${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_sealed_interface
    COMMAND muc build "${MUC_SEALED_INTERFACE}" -o "${MUC_SEALED_INTERFACE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_sealed_missing_implementer
    COMMAND muc --check "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/sealed_missing.mu")
  set_tests_properties(cli_check_sealed_missing_implementer PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_sealed_missing_null
    COMMAND muc --check "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/sealed_missing_null.mu")
  set_tests_properties(cli_check_sealed_missing_null PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_sealed_sub_not_sealed
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/sealed_sub_not_sealed.mu")
  set_tests_properties(cli_check_sealed_sub_not_sealed PROPERTIES WILL_FAIL TRUE)

  add_test(NAME cli_check_sealed_cross_library_rejected
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/gates/use_sealed_cross_library.mu")
  set_tests_properties(cli_check_sealed_cross_library_rejected PROPERTIES WILL_FAIL TRUE)

  set(MUC_STDLIB_OPTION_RESULT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/stdlib_option_result.mu")
  set(MUC_STDLIB_OPTION_RESULT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/stdlib_option_result${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_stdlib_option_result
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_STDLIB_OPTION_RESULT}" -o "${MUC_STDLIB_OPTION_RESULT_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXTEND_METHODS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/extend_methods.mu")
  set(MUC_EXTEND_METHODS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/extend_methods${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_extend_methods
    COMMAND muc build "${MUC_EXTEND_METHODS}" -o "${MUC_EXTEND_METHODS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STDLIB_OPTION_METHODS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/stdlib_option_methods.mu")
  set(MUC_STDLIB_OPTION_METHODS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/stdlib_option_methods${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_stdlib_option_methods
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_STDLIB_OPTION_METHODS}" -o "${MUC_STDLIB_OPTION_METHODS_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_TYPE_ALIASES
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/type_aliases.mu")
  set(MUC_TYPE_ALIASES_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/type_aliases${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_type_aliases
    COMMAND muc build "${MUC_TYPE_ALIASES}" -o "${MUC_TYPE_ALIASES_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_TYPE_ALIAS_DYNAMIC_FN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/type_alias_dynamic_fn.mu")
  set(MUC_TYPE_ALIAS_DYNAMIC_FN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/type_alias_dynamic_fn${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_type_alias_dynamic_fn
    COMMAND muc build "${MUC_TYPE_ALIAS_DYNAMIC_FN}" -o "${MUC_TYPE_ALIAS_DYNAMIC_FN_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_check_alias_recursive
    COMMAND muc --check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/alias_recursive.mu")
  set_tests_properties(cli_check_alias_recursive PROPERTIES WILL_FAIL TRUE)

  set(MUC_CSTD_STDINT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/cstd_stdint.mu")
  set(MUC_CSTD_STDINT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/cstd_stdint${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_cstd_stdint
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_CSTD_STDINT}" -o "${MUC_CSTD_STDINT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IS_PATTERN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/is_pattern.mu")
  set(MUC_IS_PATTERN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/is_pattern${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_is_pattern
    COMMAND muc build "${MUC_IS_PATTERN}" -o "${MUC_IS_PATTERN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CSTD_BASICS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/cstd_basics.mu")
  set(MUC_CSTD_BASICS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/cstd_basics${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_cstd_basics
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_CSTD_BASICS}" -o "${MUC_CSTD_BASICS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STDLIB_STRING
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/stdlib_string.mu")
  set(MUC_STDLIB_STRING_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/stdlib_string${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_stdlib_string
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_STDLIB_STRING}" -o "${MUC_STDLIB_STRING_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STDLIB_MEM
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/stdlib_mem.mu")
  set(MUC_STDLIB_MEM_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/stdlib_mem${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_stdlib_mem
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_STDLIB_MEM}" -o "${MUC_STDLIB_MEM_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  add_test(NAME cli_stdlib_datetime_size_guard
    COMMAND "${CMAKE_COMMAND}"
            "-DMUC=$<TARGET_FILE:muc>"
            "-DCC=${CMAKE_C_COMPILER}"
            "-DLIBS=${CMAKE_CURRENT_SOURCE_DIR}/libs"
            "-DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures"
            "-DEXT=${CMAKE_EXECUTABLE_SUFFIX}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_stdlib_datetime_size"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/run_stdlib_datetime_size.cmake")

  set(MUC_EMPTY_STRUCT_MEM
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/empty_struct_mem.mu")
  set(MUC_EMPTY_STRUCT_MEM_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/empty_struct_mem${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_empty_struct_mem
    COMMAND muc -I "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            build "${MUC_EMPTY_STRUCT_MEM}" -o "${MUC_EMPTY_STRUCT_MEM_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_MULTIDIM
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_multidim.mu")
  set(MUC_DYNAMIC_MULTIDIM_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_multidim${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_multidim
    COMMAND muc build "${MUC_DYNAMIC_MULTIDIM}" -o "${MUC_DYNAMIC_MULTIDIM_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_BORROW_GUARD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/borrow_guard.mu")
  set(MUC_BORROW_GUARD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/borrow_guard${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_borrow_guard
    COMMAND muc build "${MUC_BORROW_GUARD}" -o "${MUC_BORROW_GUARD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_BORROW_GUARD_ARRAY
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/borrow_guard_array.mu")
  set(MUC_BORROW_GUARD_ARRAY_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/borrow_guard_array${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_borrow_guard_array
    COMMAND muc build "${MUC_BORROW_GUARD_ARRAY}" -o "${MUC_BORROW_GUARD_ARRAY_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_VARIANT_RC
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/variant_rc.mu")
  set(MUC_VARIANT_RC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/variant_rc${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_variant_rc
    COMMAND muc build "${MUC_VARIANT_RC}" -o "${MUC_VARIANT_RC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_BLOCK_SCOPE_RC
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/block_scope_rc.mu")
  set(MUC_BLOCK_SCOPE_RC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/block_scope_rc${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_block_scope_rc
    COMMAND muc build "${MUC_BLOCK_SCOPE_RC}" -o "${MUC_BLOCK_SCOPE_RC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH_RANGE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match_range.mu")
  set(MUC_MATCH_RANGE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/match_range${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match_range
    COMMAND muc build "${MUC_MATCH_RANGE}" -o "${MUC_MATCH_RANGE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH_GUARD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match_guard.mu")
  set(MUC_MATCH_GUARD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/match_guard${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match_guard
    COMMAND muc build "${MUC_MATCH_GUARD}" -o "${MUC_MATCH_GUARD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH_NULL_GUARD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match_null_guard.mu")
  set(MUC_MATCH_NULL_GUARD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/match_null_guard${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match_null_guard
    COMMAND muc build "${MUC_MATCH_NULL_GUARD}" -o "${MUC_MATCH_NULL_GUARD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE_IS_AS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface_is_as.mu")
  set(MUC_STATIC_INTERFACE_IS_AS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface_is_as${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface_is_as
    COMMAND muc build "${MUC_STATIC_INTERFACE_IS_AS}" -o "${MUC_STATIC_INTERFACE_IS_AS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH_TYPE_PATTERN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match_type_pattern.mu")
  set(MUC_MATCH_TYPE_PATTERN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/match_type_pattern${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match_type_pattern
    COMMAND muc build "${MUC_MATCH_TYPE_PATTERN}" -o "${MUC_MATCH_TYPE_PATTERN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MATCH_TYPE_GUARD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/match_type_guard.mu")
  set(MUC_MATCH_TYPE_GUARD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/match_type_guard${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_match_type_guard
    COMMAND muc build "${MUC_MATCH_TYPE_GUARD}" -o "${MUC_MATCH_TYPE_GUARD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CLASS_IS_AS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/class_is_as.mu")
  set(MUC_CLASS_IS_AS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/class_is_as${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_class_is_as
    COMMAND muc build "${MUC_CLASS_IS_AS}" -o "${MUC_CLASS_IS_AS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DEFAULT_PARAMS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/default_params.mu")
  set(MUC_DEFAULT_PARAMS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/default_params${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_default_params
    COMMAND muc build "${MUC_DEFAULT_PARAMS}" -o "${MUC_DEFAULT_PARAMS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_EQUALITY
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_equality.mu")
  set(MUC_STRING_EQUALITY_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_equality${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_equality
    COMMAND muc build "${MUC_STRING_EQUALITY}" -o "${MUC_STRING_EQUALITY_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FOR_MOVE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/for_move.mu")
  set(MUC_FOR_MOVE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/for_move${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_for_move
    COMMAND muc build "${MUC_FOR_MOVE}" -o "${MUC_FOR_MOVE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_WEAK_TYPE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/weak_type.mu")
  set(MUC_WEAK_TYPE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/weak_type${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_weak_type
    COMMAND muc build "${MUC_WEAK_TYPE}" -o "${MUC_WEAK_TYPE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_VARIANT_GUARD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/variant_guard.mu")
  set(MUC_VARIANT_GUARD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/variant_guard${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_variant_guard
    COMMAND muc build "${MUC_VARIANT_GUARD}" -o "${MUC_VARIANT_GUARD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_MULTI_DECLARATORS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/multi_declarators.mu")
  set(MUC_MULTI_DECLARATORS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/multi_declarators${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_multi_declarators
    COMMAND muc build "${MUC_MULTI_DECLARATORS}" -o "${MUC_MULTI_DECLARATORS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GLOBAL_MEMBERS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/global_members.mu")
  set(MUC_GLOBAL_MEMBERS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/global_members${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_global_members
    COMMAND muc build "${MUC_GLOBAL_MEMBERS}" -o "${MUC_GLOBAL_MEMBERS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FOR_MOVE_HOOK
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/for_move_hook.mu")
  set(MUC_FOR_MOVE_HOOK_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/for_move_hook${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_for_move_hook
    COMMAND muc build "${MUC_FOR_MOVE_HOOK}" -o "${MUC_FOR_MOVE_HOOK_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FOR_MOVE_HOOK_CONTAINERS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/for_move_hook_containers.mu")
  set(MUC_FOR_MOVE_HOOK_CONTAINERS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/for_move_hook_containers${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_for_move_hook_containers
    COMMAND muc build "${MUC_FOR_MOVE_HOOK_CONTAINERS}" -o "${MUC_FOR_MOVE_HOOK_CONTAINERS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CONSTRAINT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/constraint.mu")
  set(MUC_CONSTRAINT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/constraint${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_constraint
    COMMAND muc build "${MUC_CONSTRAINT}" -o "${MUC_CONSTRAINT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_VARARGS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/varargs.mu")
  set(MUC_VARARGS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/varargs${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_varargs
    COMMAND muc build "${MUC_VARARGS}" -o "${MUC_VARARGS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FNPTR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fnptr.mu")
  set(MUC_FNPTR_EXE "${CMAKE_CURRENT_BINARY_DIR}/tests/fnptr${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fnptr
    COMMAND muc build "${MUC_FNPTR}" -o "${MUC_FNPTR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FN_TYPE_FLAGS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fn_type_flags.mu")
  set(MUC_FN_TYPE_FLAGS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fn_type_flags${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fn_type_flags
    COMMAND muc build "${MUC_FN_TYPE_FLAGS}" -o "${MUC_FN_TYPE_FLAGS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXPORT_VAR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/export_var.mu")
  set(MUC_EXPORT_VAR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/export_var${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_export_var
    COMMAND muc build "${MUC_EXPORT_VAR}" -o "${MUC_EXPORT_VAR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_METHODS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_methods.mu")
  set(MUC_STRING_METHODS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_methods${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_methods
    COMMAND muc build "${MUC_STRING_METHODS}" -o "${MUC_STRING_METHODS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_AT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_at.mu")
  set(MUC_STRING_AT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_at${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_at
    COMMAND muc build "${MUC_STRING_AT}" -o "${MUC_STRING_AT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_CONCAT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_concat.mu")
  set(MUC_STRING_CONCAT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_concat${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_concat
    COMMAND muc build "${MUC_STRING_CONCAT}" -o "${MUC_STRING_CONCAT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_ADD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_add.mu")
  set(MUC_STRING_ADD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_add${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_add
    COMMAND muc build "${MUC_STRING_ADD}" -o "${MUC_STRING_ADD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STRING_CHAR_AT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/string_char_at.mu")
  set(MUC_STRING_CHAR_AT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/string_char_at${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_string_char_at
    COMMAND muc build "${MUC_STRING_CHAR_AT}" -o "${MUC_STRING_CHAR_AT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring.mu")
  set(MUC_FSTRING_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring
    COMMAND muc build "${MUC_FSTRING}" -o "${MUC_FSTRING_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_STRUCT_METHOD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_struct_method.mu")
  set(MUC_GENERIC_STRUCT_METHOD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_struct_method${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_struct_method
    COMMAND muc build "${MUC_GENERIC_STRUCT_METHOD}" -o "${MUC_GENERIC_STRUCT_METHOD_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_EXPORT_INIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/export_init.mu")
  set(MUC_EXPORT_INIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/export_init${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_export_init
    COMMAND muc build "${MUC_EXPORT_INIT}" -o "${MUC_EXPORT_INIT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_INTERFACE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_interface.mu")
  set(MUC_GENERIC_INTERFACE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_interface${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_interface
    COMMAND muc build "${MUC_GENERIC_INTERFACE}" -o "${MUC_GENERIC_INTERFACE_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_CHAIN_CALL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/chain_call.mu")
  set(MUC_CHAIN_CALL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/chain_call${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_chain_call
    COMMAND muc build "${MUC_CHAIN_CALL}" -o "${MUC_CHAIN_CALL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_COMPOUND_INDEX
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/compound_index.mu")
  set(MUC_COMPOUND_INDEX_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/compound_index${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_compound_index
    COMMAND muc build "${MUC_COMPOUND_INDEX}" -o "${MUC_COMPOUND_INDEX_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FNPTR_FIELD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fnptr_field.mu")
  set(MUC_FNPTR_FIELD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fnptr_field${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fnptr_field
    COMMAND muc build "${MUC_FNPTR_FIELD}" -o "${MUC_FNPTR_FIELD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_PARA_EXPR
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/para_expr.mu")
  set(MUC_PARA_EXPR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/para_expr${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_para_expr
    COMMAND muc build "${MUC_PARA_EXPR}" -o "${MUC_PARA_EXPR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_PARA_FOR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/para_for.mu")
  set(MUC_PARA_FOR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/para_for${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_para_for
    COMMAND muc build "${MUC_PARA_FOR}" -o "${MUC_PARA_FOR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda.mu")
  set(MUC_LAMBDA_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda
    COMMAND muc build "${MUC_LAMBDA}" -o "${MUC_LAMBDA_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_BLOCK
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_block.mu")
  set(MUC_LAMBDA_BLOCK_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_block${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_block
    COMMAND muc build "${MUC_LAMBDA_BLOCK}" -o "${MUC_LAMBDA_BLOCK_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_NESTED_INIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/nested_init.mu")
  set(MUC_NESTED_INIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/nested_init${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_nested_init
    COMMAND muc build "${MUC_NESTED_INIT}" -o "${MUC_NESTED_INIT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_NAMED_ARGS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/named_args.mu")
  set(MUC_NAMED_ARGS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/named_args${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_named_args
    COMMAND muc build "${MUC_NAMED_ARGS}" -o "${MUC_NAMED_ARGS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_NEW_EXPR "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/new_expr.mu")
  set(MUC_NEW_EXPR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/new_expr${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_new_expr
    COMMAND muc build "${MUC_NEW_EXPR}" -o "${MUC_NEW_EXPR_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_SPEC
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_spec.mu")
  set(MUC_FSTRING_SPEC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_spec${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_spec
    COMMAND muc build "${MUC_FSTRING_SPEC}" -o "${MUC_FSTRING_SPEC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_STATIC_INTERFACE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/static_interface.mu")
  set(MUC_STATIC_INTERFACE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/static_interface${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_static_interface
    COMMAND muc build "${MUC_STATIC_INTERFACE}" -o "${MUC_STATIC_INTERFACE_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_FLOAT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_float.mu")
  set(MUC_FSTRING_FLOAT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_float${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_float
    COMMAND muc build "${MUC_FSTRING_FLOAT}" -o "${MUC_FSTRING_FLOAT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_INTERFACE_INHERIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_interface_inherit.mu")
  set(MUC_GENERIC_INTERFACE_INHERIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_interface_inherit${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_interface_inherit
    COMMAND muc build "${MUC_GENERIC_INTERFACE_INHERIT}"
            -o "${MUC_GENERIC_INTERFACE_INHERIT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_INTERFACE_ARRAY
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_array.mu")
  set(MUC_INTERFACE_ARRAY_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_array${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_array
    COMMAND muc build "${MUC_INTERFACE_ARRAY}" -o "${MUC_INTERFACE_ARRAY_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_COMPOUND_CONSTRAINT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/compound_constraint.mu")
  set(MUC_COMPOUND_CONSTRAINT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/compound_constraint${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_compound_constraint
    COMMAND muc build "${MUC_COMPOUND_CONSTRAINT}" -o "${MUC_COMPOUND_CONSTRAINT_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_PREDICATE_CONSTRAINT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/predicate_constraint.mu")
  set(MUC_PREDICATE_CONSTRAINT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/predicate_constraint${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_predicate_constraint
    COMMAND muc build "${MUC_PREDICATE_CONSTRAINT}"
            -o "${MUC_PREDICATE_CONSTRAINT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CTOR_OVERLOAD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ctor_overload.mu")
  set(MUC_CTOR_OVERLOAD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ctor_overload${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ctor_overload
    COMMAND muc build "${MUC_CTOR_OVERLOAD}" -o "${MUC_CTOR_OVERLOAD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_SELF_INTERFACE_VALUE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/self_interface_value.mu")
  set(MUC_SELF_INTERFACE_VALUE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/self_interface_value${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_self_interface_value
    COMMAND muc build "${MUC_SELF_INTERFACE_VALUE}"
            -o "${MUC_SELF_INTERFACE_VALUE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GLOBAL_CONST
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/global_const.mu")
  set(MUC_GLOBAL_CONST_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/global_const${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_global_const
    COMMAND muc build "${MUC_GLOBAL_CONST}" -o "${MUC_GLOBAL_CONST_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DELEGATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/delegate.mu")
  set(MUC_DELEGATE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/delegate${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_delegate
    COMMAND muc build "${MUC_DELEGATE}" -o "${MUC_DELEGATE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DELEGATE_NULL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/delegate_null.mu")
  set(MUC_DELEGATE_NULL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/delegate_null${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_delegate_null
    COMMAND muc build "${MUC_DELEGATE_NULL}" -o "${MUC_DELEGATE_NULL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DELEGATE_EQ
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/delegate_eq.mu")
  set(MUC_DELEGATE_EQ_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/delegate_eq${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_delegate_eq
    COMMAND muc build "${MUC_DELEGATE_EQ}" -o "${MUC_DELEGATE_EQ_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DELEGATE_EQUALS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/delegate_equals.mu")
  set(MUC_DELEGATE_EQUALS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/delegate_equals${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_delegate_equals
    COMMAND muc build "${MUC_DELEGATE_EQUALS}" -o "${MUC_DELEGATE_EQUALS_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_DELEGATE_FIELD
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/delegate_field.mu")
  set(MUC_DELEGATE_FIELD_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/delegate_field${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_delegate_field
    COMMAND muc build "${MUC_DELEGATE_FIELD}" -o "${MUC_DELEGATE_FIELD_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_BLOCK_DROP
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/block_drop.mu")
  set(MUC_BLOCK_DROP_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/block_drop${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_block_drop
    COMMAND muc build "${MUC_BLOCK_DROP}" -o "${MUC_BLOCK_DROP_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_EARLY_RETURN_DROP
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/early_return_drop.mu")
  set(MUC_EARLY_RETURN_DROP_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/early_return_drop${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_early_return_drop
    COMMAND muc build "${MUC_EARLY_RETURN_DROP}" -o "${MUC_EARLY_RETURN_DROP_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_WIDTH
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_width.mu")
  set(MUC_FSTRING_WIDTH_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_width${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_width
    COMMAND muc build "${MUC_FSTRING_WIDTH}" -o "${MUC_FSTRING_WIDTH_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_FLOAT_SPEC
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_float_spec.mu")
  set(MUC_FSTRING_FLOAT_SPEC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_float_spec${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_float_spec
    COMMAND muc build "${MUC_FSTRING_FLOAT_SPEC}" -o "${MUC_FSTRING_FLOAT_SPEC_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_ALIGN
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_align.mu")
  set(MUC_FSTRING_ALIGN_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_align${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_align
    COMMAND muc build "${MUC_FSTRING_ALIGN}" -o "${MUC_FSTRING_ALIGN_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_CENTER
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_center.mu")
  set(MUC_FSTRING_CENTER_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_center${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_center
    COMMAND muc build "${MUC_FSTRING_CENTER}" -o "${MUC_FSTRING_CENTER_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_FSTRING_FILL
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/fstring_fill.mu")
  set(MUC_FSTRING_FILL_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/fstring_fill${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_fstring_fill
    COMMAND muc build "${MUC_FSTRING_FILL}" -o "${MUC_FSTRING_FILL_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_THROW_DROP
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/throw_drop.mu")
  set(MUC_THROW_DROP_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/throw_drop${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_throw_drop
    COMMAND muc build "${MUC_THROW_DROP}" -o "${MUC_THROW_DROP_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_CALL_THROW_DROP
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/call_throw_drop.mu")
  set(MUC_CALL_THROW_DROP_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/call_throw_drop${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_call_throw_drop
    COMMAND muc build "${MUC_CALL_THROW_DROP}" -o "${MUC_CALL_THROW_DROP_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_UNWIND_TOP_DROP
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/unwind_top_drop.mu")
  set(MUC_UNWIND_TOP_DROP_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/unwind_top_drop${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_unwind_top_drop
    COMMAND muc build "${MUC_UNWIND_TOP_DROP}" -o "${MUC_UNWIND_TOP_DROP_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_CTOR_TYPED
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/ctor_typed.mu")
  set(MUC_CTOR_TYPED_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/ctor_typed${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_ctor_typed
    COMMAND muc build "${MUC_CTOR_TYPED}" -o "${MUC_CTOR_TYPED_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_ARRAY
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_array.mu")
  set(MUC_DYNAMIC_ARRAY_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_array${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_array
    COMMAND muc build "${MUC_DYNAMIC_ARRAY}" -o "${MUC_DYNAMIC_ARRAY_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_ARRAY_CLASS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_array_class.mu")
  set(MUC_DYNAMIC_ARRAY_CLASS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_array_class${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_array_class
    COMMAND muc build "${MUC_DYNAMIC_ARRAY_CLASS}"
            -o "${MUC_DYNAMIC_ARRAY_CLASS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_ARRAY_FOR
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_array_for.mu")
  set(MUC_DYNAMIC_ARRAY_FOR_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_array_for${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_array_for
    COMMAND muc build "${MUC_DYNAMIC_ARRAY_FOR}" -o "${MUC_DYNAMIC_ARRAY_FOR_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_DYNAMIC_ARRAY_STRUCT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/dynamic_array_struct.mu")
  set(MUC_DYNAMIC_ARRAY_STRUCT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/dynamic_array_struct${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_dynamic_array_struct
    COMMAND muc build "${MUC_DYNAMIC_ARRAY_STRUCT}"
            -o "${MUC_DYNAMIC_ARRAY_STRUCT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_capture.mu")
  set(MUC_LAMBDA_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_capture
    COMMAND muc build "${MUC_LAMBDA_CAPTURE}" -o "${MUC_LAMBDA_CAPTURE_EXE}"
            --run --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_CLASS_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_class_capture.mu")
  set(MUC_LAMBDA_CLASS_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_class_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_class_capture
    COMMAND muc build "${MUC_LAMBDA_CLASS_CAPTURE}"
            -o "${MUC_LAMBDA_CLASS_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_REF_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_ref_capture.mu")
  set(MUC_LAMBDA_REF_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_ref_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_ref_capture
    COMMAND muc build "${MUC_LAMBDA_REF_CAPTURE}"
            -o "${MUC_LAMBDA_REF_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_THIS_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_this_capture.mu")
  set(MUC_LAMBDA_THIS_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_this_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_this_capture
    COMMAND muc build "${MUC_LAMBDA_THIS_CAPTURE}"
            -o "${MUC_LAMBDA_THIS_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_DELEGATE_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_delegate_capture.mu")
  set(MUC_LAMBDA_DELEGATE_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_delegate_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_delegate_capture
    COMMAND muc build "${MUC_LAMBDA_DELEGATE_CAPTURE}"
            -o "${MUC_LAMBDA_DELEGATE_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_PARAM_REF_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_param_ref_capture.mu")
  set(MUC_LAMBDA_PARAM_REF_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_param_ref_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_param_ref_capture
    COMMAND muc build "${MUC_LAMBDA_PARAM_REF_CAPTURE}"
            -o "${MUC_LAMBDA_PARAM_REF_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_NESTED_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_nested_capture.mu")
  set(MUC_LAMBDA_NESTED_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_nested_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_nested_capture
    COMMAND muc build "${MUC_LAMBDA_NESTED_CAPTURE}"
            -o "${MUC_LAMBDA_NESTED_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_STRUCT_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_struct_capture.mu")
  set(MUC_LAMBDA_STRUCT_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_struct_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_struct_capture
    COMMAND muc build "${MUC_LAMBDA_STRUCT_CAPTURE}"
            -o "${MUC_LAMBDA_STRUCT_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_LAMBDA_FORWARD_CAPTURE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/lambda_forward_capture.mu")
  set(MUC_LAMBDA_FORWARD_CAPTURE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/lambda_forward_capture${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_lambda_forward_capture
    COMMAND muc build "${MUC_LAMBDA_FORWARD_CAPTURE}"
            -o "${MUC_LAMBDA_FORWARD_CAPTURE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_NOEXCEPT "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/noexcept.mu")
  set(MUC_NOEXCEPT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/noexcept${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_noexcept
    COMMAND muc build "${MUC_NOEXCEPT}" -o "${MUC_NOEXCEPT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic.mu")
  set(MUC_GENERIC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic
    COMMAND muc build "${MUC_GENERIC}" -o "${MUC_GENERIC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_GENERIC_FUNC
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/generic_func.mu")
  set(MUC_GENERIC_FUNC_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/generic_func${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_generic_func
    COMMAND muc build "${MUC_GENERIC_FUNC}" -o "${MUC_GENERIC_FUNC_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IFACE_INHERIT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_inherit.mu")
  set(MUC_IFACE_INHERIT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_inherit${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_inherit
    COMMAND muc build "${MUC_IFACE_INHERIT}" -o "${MUC_IFACE_INHERIT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_UNITS_IFACE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/units_iface/main.mu")
  set(MUC_UNITS_IFACE_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/units_iface${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_units_iface
    COMMAND muc build "${MUC_UNITS_IFACE}" -o "${MUC_UNITS_IFACE_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IFACE_DEFAULT
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_default.mu")
  set(MUC_IFACE_DEFAULT_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_default${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_default
    COMMAND muc build "${MUC_IFACE_DEFAULT}" -o "${MUC_IFACE_DEFAULT_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IFACE_UPCAST
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_upcast.mu")
  set(MUC_IFACE_UPCAST_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_upcast${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_upcast
    COMMAND muc build "${MUC_IFACE_UPCAST}" -o "${MUC_IFACE_UPCAST_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IFACE_DOWNCAST
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_downcast.mu")
  set(MUC_IFACE_DOWNCAST_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_downcast${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_downcast
    COMMAND muc build "${MUC_IFACE_DOWNCAST}" -o "${MUC_IFACE_DOWNCAST_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")

  set(MUC_IFACE_MODS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fixtures/interface_modifiers.mu")
  set(MUC_IFACE_MODS_EXE
      "${CMAKE_CURRENT_BINARY_DIR}/tests/interface_modifiers${CMAKE_EXECUTABLE_SUFFIX}")
  add_test(NAME cli_build_run_interface_modifiers
    COMMAND muc build "${MUC_IFACE_MODS}" -o "${MUC_IFACE_MODS_EXE}" --run
            --cc "${CMAKE_C_COMPILER}")
endif()
