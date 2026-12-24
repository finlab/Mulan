// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the debug/release knobs of one compilation
// not:       safe semantics (checks stay on in release) or target facts
// pass:      config onwards
// concept:   build mode

#pragma once

#include <cstdint>

namespace muc {

enum class BuildMode { Debug, Release };
enum class OptLevel { O0, O1, O2, O3 };
// How `throw`/`try` lower: `unwind` is the default table-driven platform C++ ABI,
// `pending` is the transitional hand-written flag protocol kept for comparison, and
// `none` rejects exception constructs on targets without an unwinder.
enum class ExceptionMode { Pending, Unwind, None };
enum class Sanitizer : std::uint8_t { Address = 0, Thread = 1, Undefined = 2 };

// Explicit compiler-level opt-outs. A check that is disabled is no longer guaranteed: this is
// an unsafe/UB opt-out, not a change to the default safe contract.
struct CheckPolicy {
  bool bounds = true;
  bool null = true;
  // Signed overflow and invalid shift counts throw ArithmeticException when enabled; release
  // wraps (two's complement / masked shift) instead. Division by zero is always checked.
  bool overflow = true;
};

struct BuildConfig {
  BuildMode mode = BuildMode::Debug;
  OptLevel opt = OptLevel::O0;
  bool debug_info = true;
  bool debug_assertions = true;
  CheckPolicy checks;
  bool single_thread = false;
  ExceptionMode exception_mode = ExceptionMode::Unwind;
  // Bit `1 << static_cast<int>(Sanitizer)` for each enabled sanitizer.
  std::uint8_t sanitizers = 0;

  [[nodiscard]] bool has_sanitizer(Sanitizer sanitizer) const noexcept {
    return (sanitizers & static_cast<std::uint8_t>(1u << static_cast<int>(sanitizer))) != 0;
  }
  void enable_sanitizer(Sanitizer sanitizer) noexcept {
    sanitizers |= static_cast<std::uint8_t>(1u << static_cast<int>(sanitizer));
  }

  static BuildConfig debug() { return {}; }
  static BuildConfig release() {
    BuildConfig config;
    config.mode = BuildMode::Release;
    config.opt = OptLevel::O2;
    config.debug_info = false;
    config.debug_assertions = false;
    config.checks.overflow = false;
    return config;
  }
};

}  // namespace muc
