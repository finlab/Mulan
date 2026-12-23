// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      declaration of the driver helpers shared by the muc front end files
// not:       the CLI entry point (src/main.cpp)
// pass:      driver (support)
// concept:   driver internals

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "config/build_config.hpp"
#include "config/target_info.hpp"

namespace muc {
namespace driver_detail {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

// Driver-wide state selected by the command line before dispatch.
extern std::vector<std::filesystem::path> g_include_roots;
extern std::optional<muc::TargetInfo> g_target;
extern muc::BuildConfig g_build_config;
extern bool g_debug_info_requested;
extern bool g_single_thread;
extern std::optional<bool> g_bounds_override;
extern std::optional<bool> g_null_override;
extern std::optional<bool> g_overflow_override;
extern std::optional<muc::ExceptionMode> g_exception_mode_override;
extern std::optional<muc::OptLevel> g_opt_override;
extern std::uint32_t g_max_nesting;

std::string shell_quote(std::string_view text);
int run_command(const std::string& command);
std::string host_linker();
bool uses_msvc_linker(const std::string& cc);
std::string default_output();
std::string resolve_program(std::string_view argv0);
// True when `program` names an existing executable file, either by path or through PATH.
// Used to reject a missing `--cc` toolchain before a shell invocation prints its own
// locale-dependent "not found" text.
bool program_exists(std::string_view program);
int child_exit_code(int status);

// Prepares the embedded exception runtime for a link: writes the sources to a cache keyed by
// target/toolchain/content, compiles them with `cc`, and appends the objects in link order.
bool ensure_eh_runtime(const muc::TargetInfo& target, const std::string& cc,
                       std::vector<std::filesystem::path>& objects, std::string& error);

// Prepares the embedded sync runtime (shared-class gate) for a link.
bool ensure_sync_runtime(const muc::TargetInfo& target, const std::string& cc,
                         std::vector<std::filesystem::path>& objects, std::string& error,
                         bool with_task_runtime = false, bool debug_assertions = false);

// Prepares the embedded task runtime (M:N scheduler + task-aware sync) for a link.
bool ensure_task_runtime(const muc::TargetInfo& target, const std::string& cc,
                         std::vector<std::filesystem::path>& objects, std::string& error,
                         bool debug_assertions = false);

// Runs `muc test`; returns the process exit code.
int run_tests(const std::vector<std::string>& args,
              const std::map<std::string, std::string>& defines);

}  // namespace driver_detail
}  // namespace muc
