// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      on-demand compilation of the embedded exception runtime
// not:       the runtime sources themselves (runtime/eh) or link policy
// pass:      driver
// concept:   driver support

#include "driver_internal.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "runtime_sources.hpp"

namespace muc {
namespace driver_detail {

namespace {

std::uint64_t fnv1a(std::string_view text) {
  std::uint64_t hash = 1469598103934665603ull;
  for (const char ch : text) {
    hash ^= static_cast<unsigned char>(ch);
    hash *= 1099511628211ull;
  }
  return hash;
}

bool write_if_changed(const std::filesystem::path& path, std::string_view contents,
                      std::string& error) {
  std::error_code ignored;
  if (std::filesystem::is_regular_file(path, ignored)) {
    std::ifstream existing(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << existing.rdbuf();
    if (existing.good() && buffer.str() == contents) return true;
  }
  const std::filesystem::path temporary = path.string() + ".tmp";
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
      error = "cannot write exception runtime source: " + temporary.string();
      return false;
    }
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (!output) {
      error = "cannot write exception runtime source: " + temporary.string();
      return false;
    }
  }
  std::filesystem::remove(path, ignored);
  std::filesystem::rename(temporary, path, ignored);
  if (!std::filesystem::is_regular_file(path, ignored)) {
    error = "cannot install exception runtime source: " + path.string();
    return false;
  }
  return true;
}

}  // namespace

bool ensure_eh_runtime(const TargetInfo& target, const std::string& cc,
                       std::vector<std::filesystem::path>& objects, std::string& error) {
  if (uses_msvc_linker(cc)) {
    error = "the unwind exception runtime requires a GCC-compatible C compiler";
    return false;
  }
  const bool windows = target.os == Os::Windows;
  const std::string key = std::string(runtime_src::kHeader) + runtime_src::kSource +
                          (windows ? runtime_src::kSeh : "") + target.triple + cc;
  std::ostringstream name;
  name << std::hex << fnv1a(key);
  std::error_code ec;
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path(ec) / "muc-eh-runtime" / name.str();
  if (ec) {
    error = "cannot locate a temporary directory for the exception runtime";
    return false;
  }
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    error = "cannot create the exception runtime cache: " + directory.string();
    return false;
  }

  const std::filesystem::path header = directory / "muc_eh.h";
  const std::filesystem::path source = directory / "muc_eh.c";
  if (!write_if_changed(header, runtime_src::kHeader, error)) return false;
  if (!write_if_changed(source, runtime_src::kSource, error)) return false;

  const auto build = [&](const std::filesystem::path& from,
                         const std::filesystem::path& to) -> bool {
    if (std::filesystem::is_regular_file(to, ec)) return true;
    const std::string command = shell_quote(cc) + " -c -O2 -I " +
                                shell_quote(directory.string()) + " " +
                                shell_quote(from.string()) + " -o " +
                                shell_quote(to.string());
    if (run_command(command) != 0) {
      error = "cannot build the exception runtime: " + command;
      return false;
    }
    return std::filesystem::is_regular_file(to, ec);
  };

  const std::filesystem::path main_object = directory / "muc_eh.o";
  if (!build(source, main_object)) {
    if (error.empty()) error = "exception runtime compilation produced no object";
    return false;
  }
  objects.push_back(main_object);
  if (windows) {
    const std::filesystem::path shim = directory / "muc_eh_seh.c";
    if (!write_if_changed(shim, runtime_src::kSeh, error)) return false;
    const std::filesystem::path shim_object = directory / "muc_eh_seh.o";
    if (!build(shim, shim_object)) {
      if (error.empty()) error = "exception runtime shim produced no object";
      return false;
    }
    objects.push_back(shim_object);
  }
  return true;
}

bool ensure_sync_runtime(const TargetInfo& target, const std::string& cc,
                         std::vector<std::filesystem::path>& objects, std::string& error) {
  if (uses_msvc_linker(cc)) {
    error = "the shared-class gate runtime requires a GCC-compatible C compiler";
    return false;
  }
  const bool windows = target.os == Os::Windows;
  const std::string key = std::string(runtime_src::kSyncHeader) +
                          runtime_src::kSyncSource + target.triple + cc;
  std::ostringstream name;
  name << std::hex << fnv1a(key);
  std::error_code ec;
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path(ec) / "muc-sync-runtime" / name.str();
  if (ec) {
    error = "cannot locate a temporary directory for the sync runtime";
    return false;
  }
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    error = "cannot create the sync runtime cache: " + directory.string();
    return false;
  }

  const std::filesystem::path header = directory / "muc_gate.h";
  const std::filesystem::path source = directory / "muc_gate.c";
  if (!write_if_changed(header, runtime_src::kSyncHeader, error)) return false;
  if (!write_if_changed(source, runtime_src::kSyncSource, error)) return false;

  const std::filesystem::path object = directory / "muc_gate.o";
  if (!std::filesystem::is_regular_file(object, ec)) {
    const std::string pthread = windows ? "" : " -pthread";
    const std::string command = shell_quote(cc) + " -c -O2 -I " +
                                shell_quote(directory.string()) + pthread + " " +
                                shell_quote(source.string()) + " -o " +
                                shell_quote(object.string());
    if (run_command(command) != 0) {
      error = "cannot build the sync runtime: " + command;
      return false;
    }
    if (!std::filesystem::is_regular_file(object, ec)) {
      error = "sync runtime compilation produced no object";
      return false;
    }
  }
  objects.push_back(object);
  return true;
}

}  // namespace driver_detail
}  // namespace muc
