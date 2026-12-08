// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      small helpers shared by the MirLowering implementation files
// not:       MirLowering methods (see mir/mir_lower.hpp)
// pass:      lower (support)
// concept:   MIR lowering internals

#pragma once

#include "mir/mir.hpp"

namespace muc {
namespace mir_lower_detail {

inline mir::Operand void_operand(TypeId type) {
  return mir::Operand{type, mir::VoidValue{}};
}

}  // namespace mir_lower_detail
}  // namespace muc
