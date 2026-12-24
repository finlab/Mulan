// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

#pragma once

#include <cstddef>

// AddressSanitizer enlarges recursive HIR frames enough that the normal 256-level generic
// guard can exhaust an 8 MB Linux stack first. Keep the guard, but leave sanitizer builds
// enough headroom to report the diagnostic instead of overflowing the stack.
#if defined(__SANITIZE_ADDRESS__)
#define MUC_BUILD_ADDRESS_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define MUC_BUILD_ADDRESS_SANITIZED 1
#endif
#endif

namespace muc {

#if defined(MUC_BUILD_ADDRESS_SANITIZED)
inline constexpr std::size_t kGenericInstantiationLimit = 64;
#else
inline constexpr std::size_t kGenericInstantiationLimit = 256;
#endif

}  // namespace muc

#undef MUC_BUILD_ADDRESS_SANITIZED
