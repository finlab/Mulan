// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      hard input and recursion limits shared by every compiler phase
// not:       per-target facts (target_info.hpp) or CLI defaults (main.cpp)
// pass:      config onwards
// concept:   compiler limits

#pragma once

#include <cstddef>
#include <cstdint>

namespace muc {

// Input boundaries. Exceeding any of them stops the run with a diagnostic before memory or
// output can grow without bound.
inline constexpr std::uint64_t kMaxSourceBytes = 16ull << 20;       // one source file
inline constexpr std::uint64_t kMaxTotalSourceBytes = 64ull << 20;  // all files of a run
inline constexpr std::size_t kMaxTokensPerFile = 2'000'000;
inline constexpr std::size_t kMaxUnits = 1024;

// Recursion boundaries. The parser/HIR nesting limit is configurable through --max-nesting
// (default 256, hard ceiling 512). Every recursive traversal is bounded by construction:
//   - AST, HIR, and MIR trees by the parser nesting limit and the postfix/binary chain limit;
//   - static type graphs by kMaxTypeValueDepth (aggregates hold only shallow mirrors of
//     over-deep types, so walkers stop at the limit);
//   - interface inheritance graphs by kMaxInterfaceDepth;
//   - generic instantiation nesting by config/generic_limits.hpp, and the total number of
//     instances by kMaxGenericInstantiations (recursive generics branch exponentially).
inline constexpr std::uint32_t kDefaultMaxNesting = 256;
inline constexpr std::uint32_t kMaxMaxNesting = 512;
inline constexpr std::uint32_t kMaxTypeValueDepth = 256;
inline constexpr std::uint32_t kMaxInterfaceDepth = 256;
inline constexpr std::size_t kMaxGenericInstantiations = 4096;

}  // namespace muc
