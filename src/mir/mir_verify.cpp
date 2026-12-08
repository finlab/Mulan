// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the MIR verifier entry point
// not:       the verifier implementation (mir_verify_internal.hpp and mir_verify_*.cpp)
// pass:      mir
// concept:   MIR verification

#include "mir/mir_verify.hpp"

#include <utility>

#include "mir/mir_verify_internal.hpp"

namespace muc {

std::optional<MirVerifyFailure> verify_mir_detailed(
    const mir::MirUnit& unit, const TypeTable& types,
    const std::unordered_set<std::uint32_t>* dtor_types, MirVerifyOptions options) {
  mir_verify_detail::Verifier verifier(unit, types, dtor_types, options);
  std::optional<std::string> error = verifier.run();
  if (!error.has_value()) return std::nullopt;
  MirVerifyFailure failure;
  failure.message = std::move(*error);
  failure.span = verifier.failure_span();
  failure.user_reported = verifier.failure_user_reported();
  return failure;
}

std::optional<std::string> verify_mir(const mir::MirUnit& unit, const TypeTable& types,
                                     const std::unordered_set<std::uint32_t>* dtor_types,
                                     MirVerifyOptions options) {
  const std::optional<MirVerifyFailure> failure =
      verify_mir_detailed(unit, types, dtor_types, options);
  if (!failure.has_value()) return std::nullopt;
  return failure->message;
}

}  // namespace muc
