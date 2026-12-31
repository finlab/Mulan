// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      process/quoting/path helpers used by the driver
// not:       the test runner (driver_test_runner.cpp)
// pass:      driver
// concept:   driver helpers

#include "driver_internal.hpp"

#include "config/compiler_limits.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#endif

namespace muc {
namespace driver_detail {

// Driver-wide state shared by the front end and the test runner (see driver_internal.hpp).
std::vector<std::filesystem::path> g_include_roots;
// Explicit --target (S18.5.R11); absent means the host target.
std::optional<muc::TargetInfo> g_target;
// Build profile shared by every command that accepts the build options (S18.5.R11).
muc::BuildConfig g_build_config;
bool g_debug_info_requested = false;
bool g_single_thread = false;
// Explicit check-policy overrides; applied after the profile so they are order-independent.
std::optional<bool> g_bounds_override;
std::optional<bool> g_null_override;
std::optional<bool> g_overflow_override;
// Explicit exception-lowering mode; independent of the profile.
std::optional<muc::ExceptionMode> g_exception_mode_override;
// Explicit optimization-level override; applied after the profile so argument order is irrelevant.
std::optional<muc::OptLevel> g_opt_override;
// Parser/HIR recursion cap; the CLI option may lower or raise it (bounded by kMaxNestingLimit).
std::uint32_t g_max_nesting = kDefaultMaxNesting;

std::string shell_quote(std::string_view text) {
#ifdef _WIN32
  // cmd.exe quoting is handled by run_command's outer layer on Windows.
  return "\"" + std::string(text) + "\"";
#else
  // POSIX double quotes still expand $(...), backticks, and selected backslashes.
  // Single-quote each argument and encode an embedded apostrophe as '\''.
  std::string quoted = "'";
  for (char ch : text) {
    if (ch == '\'') {
      quoted += "'\\''";
    } else {
      quoted += ch;
    }
  }
  quoted += "'";
  return quoted;
#endif
}

// cmd.exe strips the outer quotes of `cmd /c "<first token>" ...`, so a command whose first
// token is quoted needs one more layer. POSIX sh is fine with the command as built.
int run_command(const std::string& command) {
#ifdef _WIN32
  const std::string wrapped = "\"" + command + "\"";
  const int wide_length = MultiByteToWideChar(CP_UTF8, 0, wrapped.data(),
                                              static_cast<int>(wrapped.size()),
                                              nullptr, 0);
  if (wide_length <= 0) return -1;
  std::vector<wchar_t> wide(static_cast<std::size_t>(wide_length) + 1, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, wrapped.data(), static_cast<int>(wrapped.size()),
                      wide.data(), wide_length);
  return _wsystem(wide.data());
#else
  return std::system(command.c_str());
#endif
}

std::string host_linker() {
  if (const char* configured = std::getenv("MUC_CC"); configured != nullptr && *configured != '\0') {
    return configured;
  }
  return "gcc";
}

// cl/clang-cl link against the MSVC CRT; every other Windows driver is MinGW-style
// (windows-gnu object environment, ___chkstk_ms instead of __chkstk).
bool uses_msvc_linker(const std::string& cc) {
  std::string stem = std::filesystem::path(cc).stem().string();
  std::transform(stem.begin(), stem.end(), stem.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return stem == "cl" || stem == "clang-cl";
}

std::string default_output() {
#ifdef _WIN32
  return "a.exe";
#else
  return "a.out";
#endif
}


std::string resolve_program(std::string_view argv0) {
  std::error_code ec;
  const std::filesystem::path given{std::string(argv0)};
  if (given.has_parent_path() || std::filesystem::exists(given, ec)) {
    const auto absolute = std::filesystem::absolute(given, ec);
    return ec ? given.string() : absolute.string();
  }
  if (const char* path = std::getenv("PATH"); path != nullptr) {
#ifdef _WIN32
    constexpr char kSeparator = ';';
    const std::vector<std::string> suffixes{"", ".exe", ".cmd", ".bat", ".com"};
#else
    constexpr char kSeparator = ':';
    const std::vector<std::string> suffixes{""};
#endif
    std::string_view entries(path);
    while (!entries.empty()) {
      const std::size_t separator = entries.find(kSeparator);
      const std::string directory(entries.substr(0, separator));
      if (!directory.empty()) {
        for (const std::string& suffix : suffixes) {
          std::filesystem::path candidate(directory);
          candidate /= std::string(argv0) + suffix;
          if (std::filesystem::is_regular_file(candidate, ec)) {
            return std::filesystem::absolute(candidate, ec).string();
          }
        }
      }
      if (separator == std::string_view::npos) break;
      entries.remove_prefix(separator + 1);
    }
  }
  return std::string(argv0);
}

bool program_exists(std::string_view program) {
  if (program.empty()) return false;
  std::error_code ec;
  const std::filesystem::path resolved = resolve_program(program);
  return std::filesystem::is_regular_file(resolved, ec);
}

int child_exit_code(int status) {
#ifdef _WIN32
  return status;
#else
  if (status == -1) return -1;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return -1;
#endif
}


}  // namespace driver_detail
}  // namespace muc
