// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      on-demand compilation of the embedded exception runtime
// not:       the runtime sources themselves (runtime/eh) or link policy
// pass:      driver
// concept:   driver support

#include "driver_internal.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "runtime_sources.hpp"

namespace muc {
namespace driver_detail {

namespace {

// Compiling the embedded runtime is cheap; a writer holds the lock for well under a
// second. The stale threshold is generous enough for heavily loaded CI but well below the
// 60 s acquisition timeout, so a crashed writer cannot wedge later builds.
constexpr int kLockAttempts = 3000;
constexpr auto kLockRetry = std::chrono::milliseconds(20);
constexpr auto kStaleLockAge = std::chrono::seconds(30);

// Serializes source installation and object compilation for one runtime cache directory.
// Parallel compilation (regression --jobs) otherwise lets two muc processes write the same
// .tmp/.o paths; the observed symptoms were truncated objects ("file format not
// recognized") and failed renames ("cannot install exception runtime source").
class CacheLock {
 public:
  CacheLock() = default;
  CacheLock(const CacheLock&) = delete;
  CacheLock& operator=(const CacheLock&) = delete;
  ~CacheLock() {
    if (path_.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  bool acquire(const std::filesystem::path& directory, std::string& error) {
    path_ = directory / ".lock";
    for (int attempt = 0; attempt < kLockAttempts; ++attempt) {
      std::error_code ec;
      if (std::filesystem::create_directory(path_, ec)) return true;
      std::error_code inspect;
      if (std::filesystem::is_regular_file(path_, inspect)) {
        // A file at the lock path can only be corruption; drop it and retry.
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
        continue;
      }
      std::error_code time_error;
      const auto modified = std::filesystem::last_write_time(path_, time_error);
      if (!time_error &&
          std::filesystem::file_time_type::clock::now() - modified > kStaleLockAge) {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
        continue;
      }
      std::this_thread::sleep_for(kLockRetry);
    }
    error = "timed out waiting for the runtime cache lock: " + path_.string();
    path_.clear();
    return false;
  }

 private:
  std::filesystem::path path_;
};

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
  CacheLock lock;
  if (!lock.acquire(directory, error)) return false;

  const std::filesystem::path header = directory / "muc_eh.h";
  const std::filesystem::path source = directory / "muc_eh.c";
  if (!write_if_changed(header, runtime_src::kHeader, error)) return false;
  if (!write_if_changed(source, runtime_src::kSource, error)) return false;

  const auto build = [&](const std::filesystem::path& from,
                         const std::filesystem::path& to) -> bool {
    std::error_code local;
    if (std::filesystem::is_regular_file(to, local) && !local) {
      std::error_code size_error;
      if (std::filesystem::file_size(to, size_error) > 0 && !size_error) return true;
    }
    const std::filesystem::path temporary = to.string() + ".tmp";
    const std::string command = shell_quote(cc) + " -c -O2 -I " +
                                shell_quote(directory.string()) + " " +
                                shell_quote(from.string()) + " -o " +
                                shell_quote(temporary.string());
    if (run_command(command) != 0) {
      error = "cannot build the exception runtime: " + command;
      return false;
    }
    if (!std::filesystem::is_regular_file(temporary, local)) {
      error = "exception runtime compilation produced no object: " + temporary.string();
      return false;
    }
    std::filesystem::rename(temporary, to, local);
    if (local) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      if (!std::filesystem::is_regular_file(to, ignored)) {
        error = "cannot install the exception runtime object: " + to.string();
        return false;
      }
    }
    return true;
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
                         std::vector<std::filesystem::path>& objects, std::string& error,
                         bool with_task_runtime, bool debug_assertions) {
  if (uses_msvc_linker(cc)) {
    error = "the shared-class gate runtime requires a GCC-compatible C compiler";
    return false;
  }
  const bool windows = target.os == Os::Windows;
  const std::string task_part =
      with_task_runtime ? std::string(runtime_src::kTaskHeader) +
                              runtime_src::kTaskSyncHeader
                        : std::string();
  const std::string key = std::string(runtime_src::kSyncHeader) +
                          runtime_src::kSyncSource + task_part + target.triple + cc +
                          (debug_assertions ? "|debug" : "|release");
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
  CacheLock lock;
  if (!lock.acquire(directory, error)) return false;

  const std::filesystem::path header = directory / "muc_gate.h";
  const std::filesystem::path source = directory / "muc_gate.c";
  if (!write_if_changed(header, runtime_src::kSyncHeader, error)) return false;
  if (!write_if_changed(source, runtime_src::kSyncSource, error)) return false;
  if (with_task_runtime) {
    if (!write_if_changed(directory / "muc_task.h", runtime_src::kTaskHeader, error) ||
        !write_if_changed(directory / "muc_task_sync.h",
                          runtime_src::kTaskSyncHeader, error)) {
      return false;
    }
  }

  const std::filesystem::path object = directory / "muc_gate.o";
  std::error_code local;
  bool object_ready = false;
  if (std::filesystem::is_regular_file(object, local) && !local) {
    std::error_code size_error;
    object_ready = std::filesystem::file_size(object, size_error) > 0 && !size_error;
  }
  if (!object_ready) {
    const std::filesystem::path temporary = object.string() + ".tmp";
    const std::string pthread = windows ? "" : " -pthread";
    const std::string task_flag = with_task_runtime ? " -DMUC_TASK_RUNTIME=1" : "";
    const std::string debug_flag = debug_assertions ? " -DMUC_TASK_DEBUG=1" : "";
    const std::string command = shell_quote(cc) + " -c -O2" + task_flag + debug_flag +
                                " -I " + shell_quote(directory.string()) + pthread + " " +
                                shell_quote(source.string()) + " -o " +
                                shell_quote(temporary.string());
    if (run_command(command) != 0) {
      error = "cannot build the sync runtime: " + command;
      return false;
    }
    if (!std::filesystem::is_regular_file(temporary, local)) {
      error = "sync runtime compilation produced no object: " + temporary.string();
      return false;
    }
    std::filesystem::rename(temporary, object, local);
    if (local) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      if (!std::filesystem::is_regular_file(object, ignored)) {
        error = "cannot install the sync runtime object: " + object.string();
        return false;
      }
    }
  }
  objects.push_back(object);
  return true;
}


bool ensure_task_runtime(const TargetInfo& target, const std::string& cc,
                         std::vector<std::filesystem::path>& objects, std::string& error,
                         bool debug_assertions) {
  if (uses_msvc_linker(cc)) {
    error = "the task runtime requires a GCC-compatible C compiler";
    return false;
  }
  if (!target.supports_task_runtime()) {
    error = "the task runtime backend is not implemented for target '" +
            target.triple + "'";
    return false;
  }
  const bool windows = target.os == Os::Windows;
  const bool aarch64 = target.arch == Arch::AArch64;
  const std::string key = std::string(runtime_src::kTaskHeader) +
                          runtime_src::kTaskSyncHeader +
                          runtime_src::kTaskContextHeader +
                          runtime_src::kTaskSource +
                          runtime_src::kTaskContextSource +
                          runtime_src::kTaskContextAarch64Source +
                          runtime_src::kTaskDescriptorNameSource + target.triple + cc +
                          (debug_assertions ? "|debug" : "|release");
  std::ostringstream name;
  name << std::hex << fnv1a(key);
  std::error_code ec;
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path(ec) / "muc-task-runtime" / name.str();
  if (ec) {
    error = "cannot locate a temporary directory for the task runtime";
    return false;
  }
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    error = "cannot create the task runtime cache: " + directory.string();
    return false;
  }
  CacheLock lock;
  if (!lock.acquire(directory, error)) return false;

  const std::filesystem::path source = directory / "muc_task.c";
  const std::filesystem::path context =
      directory / (aarch64 ? "muc_context_aarch64.S" : "muc_context_x86_64.S");
  const char* context_source = aarch64 ? runtime_src::kTaskContextAarch64Source
                                       : runtime_src::kTaskContextSource;
  const std::filesystem::path descriptor = directory / "descriptor_name.c";
  if (!write_if_changed(directory / "muc_task.h", runtime_src::kTaskHeader, error) ||
      !write_if_changed(directory / "muc_task_sync.h",
                        runtime_src::kTaskSyncHeader, error) ||
      !write_if_changed(directory / "muc_context.h", runtime_src::kTaskContextHeader,
                        error) ||
      !write_if_changed(source, runtime_src::kTaskSource, error) ||
      !write_if_changed(context, context_source, error) ||
      !write_if_changed(descriptor, runtime_src::kTaskDescriptorNameSource, error)) {
    return false;
  }

  const auto compile = [&](const std::filesystem::path& input,
                           const std::filesystem::path& object) -> bool {
    std::error_code local;
    bool ready = false;
    if (std::filesystem::is_regular_file(object, local) && !local) {
      std::error_code size_error;
      ready = std::filesystem::file_size(object, size_error) > 0 && !size_error;
    }
    if (ready) return true;
    const std::filesystem::path temporary = object.string() + ".tmp";
    const std::string pthread = windows ? "" : " -pthread";
    const std::string debug_flag = debug_assertions ? " -DMUC_TASK_DEBUG=1" : "";
    // -fno-omit-frame-pointer keeps the suspended-task backtrace walk working through
    // runtime C frames (the deadlock watchdog reads saved frames of blocked tasks).
    const std::string command = shell_quote(cc) + " -c -O2 -fno-omit-frame-pointer" +
                                debug_flag + " -I " +
                                shell_quote(directory.string()) + pthread + " " +
                                shell_quote(input.string()) + " -o " +
                                shell_quote(temporary.string());
    if (run_command(command) != 0) {
      error = "cannot build the task runtime: " + command;
      return false;
    }
    if (!std::filesystem::is_regular_file(temporary, local)) {
      error = "task runtime compilation produced no object: " + temporary.string();
      return false;
    }
    std::filesystem::rename(temporary, object, local);
    if (local) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      if (!std::filesystem::is_regular_file(object, ignored)) {
        error = "cannot install the task runtime object: " + object.string();
        return false;
      }
    }
    return true;
  };
  const std::filesystem::path source_object = directory / "muc_task.o";
  const std::filesystem::path context_object =
      directory / (aarch64 ? "muc_context_aarch64.o" : "muc_context_x86_64.o");
  const std::filesystem::path descriptor_object = directory / "descriptor_name.o";
  if (!compile(source, source_object) || !compile(context, context_object) ||
      !compile(descriptor, descriptor_object)) {
    return false;
  }
  objects.push_back(source_object);
  objects.push_back(context_object);
  objects.push_back(descriptor_object);
  return true;
}

}  // namespace driver_detail
}  // namespace muc
