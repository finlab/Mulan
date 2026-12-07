// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      collecting the function ids referenced by a built HIR body
// not:       building (hir_builder), verifying (hir_verify), or lowering (mir)
// pass:      sema → hir
// concept:   function references

#pragma once

#include <cstdint>
#include <unordered_set>

#include "hir/hir.hpp"

namespace muc {

// Inserts every function id reachable from `function.body` into `out`: direct calls,
// function values, constructors, delegate code words, string-literal factories, new-array
// leaf constructors, and dynamic-interface method tables. Bodies without a statement are
// ignored. The traversal does not follow calls, so one pass reports one reachability level;
// lazy body building runs it to a fixpoint over newly built bodies.
void collect_function_references(const hir::HirUnit& unit, const hir::HirFunction& function,
                                 std::unordered_set<std::uint32_t>& out);

}  // namespace muc
