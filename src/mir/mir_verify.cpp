// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the MIR verifier entry point
// not:       the verifier implementation (mir_verify_internal.hpp and mir_verify_*.cpp)
// pass:      mir
// concept:   MIR verification

#include "mir/mir_verify.hpp"

#include "mir/mir_verify_internal.hpp"

namespace muc {

std::optional<std::string> verify_mir(const mir::MirUnit& unit, const TypeTable& types,
                                     const std::unordered_set<std::uint32_t>* dtor_types,
                                     MirVerifyOptions options) {
  return mir_verify_detail::Verifier(unit, types, dtor_types, options).run();
}

}  // namespace muc
