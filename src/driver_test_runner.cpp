// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the `muc test` runner
// not:       process helpers (driver_tools.cpp) and the CLI dispatch (main.cpp)
// pass:      driver
// concept:   test runner

#include "driver_internal.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace muc {
namespace driver_detail {

std::string read_test_log(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return {};
  const std::string text((std::istreambuf_iterator<char>(stream)),
                         std::istreambuf_iterator<char>());
  // Drop the driver's own "ok: <output>" status line; diagnostics and program
  // output are kept for the failure report.
  std::string filtered;
  std::size_t begin = 0;
  while (begin < text.size()) {
    const std::size_t end = text.find('\n', begin);
    const std::size_t length = (end == std::string::npos ? text.size() : end) - begin;
    const std::string_view line(text.data() + begin, length);
    if (!line.starts_with("ok: ")) {
      filtered.append(line);
      if (end != std::string::npos) filtered += '\n';
    }
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return filtered;
}

struct TestFile {
  std::filesystem::path path;
  std::string display;
};

std::vector<TestFile> discover_tests(const std::filesystem::path& root,
                                     const std::string& filter) {
  std::vector<TestFile> tests;
  std::error_code ec;
  std::filesystem::recursive_directory_iterator iterator(
      root, std::filesystem::directory_options::skip_permission_denied, ec);
  const std::filesystem::recursive_directory_iterator end;
  for (; iterator != end; iterator.increment(ec)) {
    if (ec) {
      ec.clear();
      continue;
    }
    const std::filesystem::directory_entry entry = *iterator;
    const std::string name = entry.path().filename().string();
    if (entry.is_directory(ec)) {
      if (name == "build" || name == ".git" || name == "node_modules") {
        iterator.disable_recursion_pending();
      }
      continue;
    }
    if (!entry.is_regular_file(ec)) continue;
    if (!name.starts_with("test_") || entry.path().extension() != ".mu") continue;
    std::error_code relative_ec;
    const auto relative = std::filesystem::relative(
        entry.path(), std::filesystem::current_path(), relative_ec);
    const std::string display =
        relative_ec || relative.empty() ? entry.path().string() : relative.string();
    if (!filter.empty() && display.find(filter) == std::string::npos) continue;
    tests.push_back({entry.path(), display});
  }
  std::sort(tests.begin(), tests.end(), [](const TestFile& lhs, const TestFile& rhs) {
    return lhs.display < rhs.display;
  });
  return tests;
}

bool parse_jobs(std::string_view text, unsigned& jobs) {
  if (text.empty()) return false;
  unsigned value = 0;
  for (char ch : text) {
    if (ch < '0' || ch > '9') return false;
    value = value * 10 + static_cast<unsigned>(ch - '0');
    if (value > 64) return false;
  }
  if (value == 0) return false;
  jobs = value;
  return true;
}

int run_tests(const std::vector<std::string>& args,
              const std::map<std::string, std::string>& defines) {
  std::filesystem::path root = "tests";
  std::string filter;
  std::string cc;
  unsigned jobs = std::max(1u, std::thread::hardware_concurrency());
  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string& argument = args[i];
    if (argument == "-j" || argument == "--jobs") {
      if (i + 1 >= args.size() || !parse_jobs(args[i + 1], jobs)) {
        std::cerr << "muc: " << argument << " requires an integer in 1..64\n";
        return kExitUsage;
      }
      ++i;
      continue;
    }
    if (argument.rfind("--jobs=", 0) == 0) {
      if (!parse_jobs(std::string_view(argument).substr(7), jobs)) {
        std::cerr << "muc: --jobs requires an integer in 1..64\n";
        return kExitUsage;
      }
      continue;
    }
    if (argument.rfind("-j", 0) == 0 && argument.size() > 2) {
      if (!parse_jobs(std::string_view(argument).substr(2), jobs)) {
        std::cerr << "muc: -j requires an integer in 1..64\n";
        return kExitUsage;
      }
      continue;
    }
    if (argument == "--filter") {
      if (i + 1 >= args.size()) {
        std::cerr << "muc: --filter requires a substring\n";
        return kExitUsage;
      }
      filter = args[++i];
      continue;
    }
    if (argument.rfind("--filter=", 0) == 0) {
      filter = argument.substr(9);
      continue;
    }
    if (argument == "--cc") {
      if (i + 1 >= args.size()) {
        std::cerr << "muc: --cc requires a compiler command\n";
        return kExitUsage;
      }
      cc = args[++i];
      continue;
    }
    if (argument.rfind("--cc=", 0) == 0) {
      cc = argument.substr(5);
      continue;
    }
    if (!argument.empty() && argument[0] == '-') {
      std::cerr << "muc: unknown test option '" << argument << "'\n";
      return kExitUsage;
    }
    root = argument;
  }

  std::error_code ec;
  if (!std::filesystem::is_directory(root, ec)) {
    std::cerr << "muc: test directory '" << root.string() << "' does not exist\n";
    return kExitFailure;
  }
  std::vector<TestFile> tests = discover_tests(root, "");
  if (tests.empty()) {
    std::cerr << "muc: no test_*.mu files found under '" << root.string() << "'\n";
    return kExitFailure;
  }
  if (!filter.empty()) {
    std::erase_if(tests, [&](const TestFile& test) {
      return test.display.find(filter) == std::string::npos;
    });
    if (tests.empty()) {
      std::cerr << "muc: no tests matched filter '" << filter << "' under '"
                << root.string() << "'\n";
      return kExitFailure;
    }
  }

  std::string flags;
  if (g_build_config.mode == muc::BuildMode::Release) flags += " --release";
  if (g_opt_override.has_value()) {
    flags += std::string(" -O") +
             static_cast<char>('0' + static_cast<int>(*g_opt_override));
  }
  if (g_single_thread) flags += " --single-thread";
  if (g_debug_info_requested) flags += " -g";
  if (g_bounds_override.has_value()) {
    flags += std::string(" --bounds=") + (*g_bounds_override ? "on" : "off");
  }
  if (g_null_override.has_value()) {
    flags += std::string(" --null=") + (*g_null_override ? "on" : "off");
  }
  if (g_overflow_override.has_value()) {
    flags += std::string(" --overflow=") + (*g_overflow_override ? "on" : "off");
  }
  if (g_exception_mode_override.has_value()) {
    const char* name = "pending";
    if (*g_exception_mode_override == muc::ExceptionMode::Unwind) name = "unwind";
    if (*g_exception_mode_override == muc::ExceptionMode::None) name = "none";
    flags += std::string(" --eh=") + name;
  }
  if (g_max_nesting != 256) flags += " --max-nesting=" + std::to_string(g_max_nesting);
  for (const auto& [name, value] : defines) {
    flags += " --define " + shell_quote(name + "=" + value);
  }
  for (const std::filesystem::path& include : g_include_roots) {
    flags += " -I " + shell_quote(include.string());
  }

  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path temp =
      std::filesystem::temp_directory_path(ec) / ("muc-test-" + std::to_string(stamp));
  std::filesystem::create_directories(temp, ec);
  if (ec) {
    std::cerr << "muc: cannot create the test output directory: " << ec.message() << '\n';
    return kExitFailure;
  }

  const std::string self = resolve_program(args[0]);
#ifdef _WIN32
  constexpr const char* kExecutableSuffix = ".exe";
#else
  constexpr const char* kExecutableSuffix = "";
#endif

  struct TestJob {
    std::string display;
    std::filesystem::path entry;
    std::string unit;
    std::string test_name;
    std::string return_kind;
    bool program = false;
  };
  std::vector<TestJob> test_jobs;
  for (const TestFile& test : tests) {
    const std::filesystem::path list_log =
        temp / ("list" + std::to_string(test_jobs.size()) + ".log");
    const std::string list_command = shell_quote(self) + " --list-tests " +
                                     shell_quote(test.path.string()) + " > " +
                                     shell_quote(list_log.string()) + " 2>&1";
    const int list_status = child_exit_code(run_command(list_command));
    const std::string listed = list_status == 0 ? read_test_log(list_log) : std::string();
    std::size_t begin = 0;
    bool found = false;
    while (begin < listed.size()) {
      const std::size_t end = listed.find('\n', begin);
      std::string line = listed.substr(
          begin, (end == std::string::npos ? listed.size() : end) - begin);
      begin = end == std::string::npos ? listed.size() : end + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.empty()) continue;
      const std::size_t first = line.find('\t');
      const std::size_t second =
          first == std::string::npos ? std::string::npos : line.find('\t', first + 1);
      if (first == std::string::npos || second == std::string::npos) continue;
      TestJob job;
      job.entry = test.path;
      job.unit = line.substr(0, first);
      job.test_name = line.substr(first + 1, second - first - 1);
      job.return_kind = line.substr(second + 1);
      job.display = test.display + ":" + job.test_name;
      if (!filter.empty() && job.display.find(filter) == std::string::npos) continue;
      test_jobs.push_back(std::move(job));
      found = true;
    }
    if (!found) {
      if (!filter.empty() && test.display.find(filter) == std::string::npos) continue;
      TestJob job;
      job.entry = test.path;
      job.display = test.display;
      job.program = true;
      test_jobs.push_back(std::move(job));
    }
  }
  if (test_jobs.empty()) {
    std::cerr << "muc: no tests matched under '" << root.string() << "'\n";
    return kExitFailure;
  }

  struct Outcome {
    std::string display;
    int code = -1;
    std::string log;
  };
  std::vector<Outcome> outcomes(test_jobs.size());
  std::atomic<std::size_t> next{0};
  const auto worker = [&]() {
    for (;;) {
      const std::size_t index = next.fetch_add(1);
      if (index >= test_jobs.size()) return;
      const TestJob& job = test_jobs[index];
      const std::string stem = "case" + std::to_string(index);
      const std::filesystem::path output = temp / (stem + kExecutableSuffix);
      const std::filesystem::path log = temp / (stem + ".log");
      std::string command;
      if (job.program) {
        command = shell_quote(self) + " build " +
                  shell_quote(job.entry.string()) + " -o " +
                  shell_quote(output.string()) + " --run" + flags;
      } else {
        const std::filesystem::path harness = temp / (stem + ".mu");
        {
          std::ofstream stream(harness, std::ios::binary);
          stream << "unit " << stem << ";\nuse " << job.unit << ";\n\nint main() {\n";
          if (job.return_kind == "int") {
            stream << "    if " << job.unit << "." << job.test_name
                   << "() != 0 { return 1; }\n";
          } else {
            stream << "    " << job.unit << "." << job.test_name << "();\n";
          }
          stream << "    return 0;\n}\n";
        }
        command = shell_quote(self) + " build " + shell_quote(harness.string()) +
                  " -o " + shell_quote(output.string()) + " --run" + flags +
                  " -I " + shell_quote(root.string()) + " -I " +
                  shell_quote(job.entry.parent_path().string());
      }
      if (!cc.empty()) command += " --cc " + shell_quote(cc);
      command += " > " + shell_quote(log.string()) + " 2>&1";
      const int status = child_exit_code(run_command(command));
      outcomes[index] = {job.display, status, read_test_log(log)};
    }
  };

  std::vector<std::thread> workers;
  const unsigned worker_count =
      std::min<unsigned>(jobs, static_cast<unsigned>(test_jobs.size()));
  workers.reserve(worker_count);
  for (unsigned i = 0; i < worker_count; ++i) workers.emplace_back(worker);
  for (std::thread& thread : workers) thread.join();

  std::size_t passed = 0;
  for (const Outcome& outcome : outcomes) {
    if (outcome.code == 0) {
      ++passed;
      std::cout << "ok: " << outcome.display << '\n';
      continue;
    }
    std::cout << "FAIL: " << outcome.display << " (exit " << outcome.code << ")\n";
    if (!outcome.log.empty()) {
      std::cout << outcome.log;
      if (outcome.log.back() != '\n') std::cout << '\n';
    }
  }
  std::cout << passed << " passed, " << outcomes.size() - passed << " failed, "
            << outcomes.size() << " total\n";
  std::filesystem::remove_all(temp, ec);
  return passed == outcomes.size() ? kExitOk : kExitFailure;
}


}  // namespace driver_detail
}  // namespace muc
