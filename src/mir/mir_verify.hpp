// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      MIR invariants: CFG shape, types, and definite initialization
// not:       lowering or codegen; internal invariant violations are compiler errors, while
//            user safety violations (bad mem intrinsics) carry a span for the driver
// pass:      mir
// concept:   MIR verification

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>

#include "mir/mir.hpp"
#include "types/type_table.hpp"

namespace muc {

// Runtime checks the compilation policy requires. An explicit `--bounds=off` / `--null=off`
// UB opt-out disables the corresponding requirement; the checks may then be absent.
struct MirVerifyOptions {
  bool bounds_checks = true;
  bool null_checks = true;
};

// A failed verification. Internal invariants mean the compiler produced inconsistent MIR;
// user_reported marks a safety-rule violation in user code (currently invalid mem intrinsic
// calls), which the driver reports as a normal diagnostic at `span`.
struct MirVerifyFailure {
  std::string message;
  Span span;
  bool user_reported = false;
};

// Returns the first violated invariant, or nullopt when the unit is well formed. Drop/guard/
// check/EH invariants are added together with those MIR features. `dtor_types` lists the
// types that declare a user destructor (the type table cannot see them).
[[nodiscard]] std::optional<std::string> verify_mir(
    const mir::MirUnit& unit, const TypeTable& types,
    const std::unordered_set<std::uint32_t>* dtor_types = nullptr,
    MirVerifyOptions options = {});

// Same check, keeping the failure category and source span so the driver can report a
// user-code violation as a diagnostic instead of an internal error.
[[nodiscard]] std::optional<MirVerifyFailure> verify_mir_detailed(
    const mir::MirUnit& unit, const TypeTable& types,
    const std::unordered_set<std::uint32_t>* dtor_types = nullptr,
    MirVerifyOptions options = {});

}  // namespace muc
