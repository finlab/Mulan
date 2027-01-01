// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      initialization and borrow-guard verification
// not:       type queries and check ordering
// pass:      mir
// concept:   MIR verification

#include "mir/mir_verify_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace muc {
namespace mir_verify_detail {

  void Verifier::verify_initialization(const mir::MirFunction& function, std::size_t function_index,
                             const std::vector<bool>& is_param) {
    const std::size_t locals = function.locals.size();
    const std::size_t blocks = function.blocks.size();
    std::vector<std::vector<BlockId>> predecessors(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      const mir::BasicBlock& block = function.blocks[b];
      // Safety checks branch to their fail block from the middle of the block.
      for (const mir::Stmt& statement : block.stmts) {
        if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
          if (check->fail.valid() && check->fail.value() < blocks) {
            predecessors[check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* cast =
                       std::get_if<mir::DynamicCastStmt>(&statement.data)) {
          if (cast->fail.valid() && cast->fail.value() < blocks) {
            predecessors[cast->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* tag_check =
                       std::get_if<mir::TagCheckStmt>(&statement.data)) {
          if (tag_check->fail.valid() && tag_check->fail.value() < blocks) {
            predecessors[tag_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* borrow =
                       std::get_if<mir::BorrowCheckStmt>(&statement.data)) {
          if (borrow->fail.valid() && borrow->fail.value() < blocks) {
            predecessors[borrow->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* null_check =
                       std::get_if<mir::CheckNullStmt>(&statement.data)) {
          if (null_check->fail.valid() && null_check->fail.value() < blocks) {
            predecessors[null_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* arithmetic_check =
                       std::get_if<mir::CheckArithmeticStmt>(&statement.data)) {
          if (arithmetic_check->fail.valid() &&
              arithmetic_check->fail.value() < blocks) {
            predecessors[arithmetic_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
          if (arithmetic_check->overflow_fail.valid() &&
              arithmetic_check->overflow_fail.value() < blocks) {
            predecessors[arithmetic_check->overflow_fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* float_check =
                       std::get_if<mir::CheckFloatToIntStmt>(&statement.data)) {
          if (float_check->fail.valid() && float_check->fail.value() < blocks) {
            predecessors[float_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* enum_check =
                       std::get_if<mir::CheckEnumValueStmt>(&statement.data)) {
          if (enum_check->fail.valid() && enum_check->fail.value() < blocks) {
            predecessors[enum_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* weak_upgrade =
                       std::get_if<mir::WeakUpgradeStmt>(&statement.data)) {
          if (weak_upgrade->throwing && weak_upgrade->fail.valid() &&
              weak_upgrade->fail.value() < blocks) {
            predecessors[weak_upgrade->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* allocate =
                       std::get_if<mir::NewArrayStmt>(&statement.data)) {
          for (const BlockId fail : {allocate->arithmetic_fail, allocate->oom_fail}) {
            if (fail.valid() && fail.value() < blocks) {
              predecessors[fail.value()].push_back(
                  BlockId{static_cast<std::uint32_t>(b)});
            }
          }
        } else if (const auto* object_alloc =
                       std::get_if<mir::AllocateStmt>(&statement.data)) {
          if (object_alloc->oom_fail.valid() &&
              object_alloc->oom_fail.value() < blocks) {
            predecessors[object_alloc->oom_fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        }
      }
      if (!block.terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              predecessors[terminator.target.value()].push_back(BlockId{static_cast<std::uint32_t>(b)});
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              predecessors[terminator.then_block.value()].push_back(
                  BlockId{static_cast<std::uint32_t>(b)});
              predecessors[terminator.else_block.value()].push_back(
                  BlockId{static_cast<std::uint32_t>(b)});
            }
          },
          *block.terminator);
    }

    // Must-analysis as a bitset: start from the universal set (everything initialized)
    // and intersect down. Starting from false would compute the wrong (least) fixpoint
    // at loop headers. A worklist revisits a block only after a predecessor's out-set
    // shrinks.
    const std::size_t words = (locals + 63) / 64;
    using Words = std::vector<std::uint64_t>;
    const auto mask_last = [&](Words& bits) {
      if (locals % 64 != 0) bits.back() &= (std::uint64_t{1} << (locals % 64)) - 1;
    };
    Words universal(words, ~std::uint64_t{0});
    if (words > 0) mask_last(universal);
    Words entry_bits(words, 0);
    for (std::size_t i = 0; i < locals; ++i) {
      if (is_param[i]) entry_bits[i >> 6] |= std::uint64_t{1} << (i & 63);
    }
    // States are interned: fail blocks, landing pads and other straight-line neighbours
    // share the same initialized set, and a dense bitset per block is blocks x locals bits
    // (quadratic) for a function with thousands of checks and thousands of locals.
    std::vector<Words> pool;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> pool_index;
    const auto intern = [&](const Words& bits) -> std::uint32_t {
      std::uint64_t hash = 1469598103934665603ull;
      for (const std::uint64_t word : bits) {
        hash ^= word;
        hash *= 1099511628211ull;
      }
      auto& bucket = pool_index[hash];
      for (const std::uint32_t id : bucket) {
        if (pool[id] == bits) return id;
      }
      const auto id = static_cast<std::uint32_t>(pool.size());
      pool.push_back(bits);
      bucket.push_back(id);
      return id;
    };
    const std::uint32_t in_zero = intern(Words(words, 0));
    const std::uint32_t out_top = intern(universal);
    std::vector<std::uint32_t> in_ids(blocks, in_zero);
    std::vector<std::uint32_t> out_ids(blocks, out_top);
    std::vector<std::vector<std::size_t>> successors(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      for (BlockId pred : predecessors[b]) {
        successors[pred.value()].push_back(b);
      }
    }
    std::vector<bool> queued(blocks, true);
    std::vector<bool> processed(blocks, false);
    std::vector<std::size_t> worklist;
    worklist.reserve(blocks);
    for (std::size_t b = 0; b < blocks; ++b) worklist.push_back(b);
    std::size_t head = 0;
    std::size_t iterations = 0;
    while (head < worklist.size()) {
      const std::size_t b = worklist[head++];
      queued[b] = false;
      const std::uint64_t budget =
          static_cast<std::uint64_t>(blocks) *
              (static_cast<std::uint64_t>(locals) + 1) * 8 +
          1024;
      if (++iterations > budget) {
        fail("function " + std::to_string(function_index) +
             ": initialization analysis did not converge");
        return;
      }
      Words in(words, 0);
      if (function.entry.value() == b) {
        in = entry_bits;
      } else {
        // Dead blocks (no predecessors) start from the universal set: they cannot run,
        // and an all-false seed would poison must-analysis joins downstream of them.
        in = universal;
        for (BlockId pred : predecessors[b]) {
          const Words& pred_out = pool[out_ids[pred.value()]];
          for (std::size_t w = 0; w < words; ++w) in[w] &= pred_out[w];
        }
      }
      const std::uint32_t in_id = intern(in);
      const bool in_changed = in_id != in_ids[b];
      in_ids[b] = in_id;
      if (!in_changed && processed[b]) continue;
      processed[b] = true;

      Words out = in;
      for (const mir::Stmt& statement : function.blocks[b].stmts) {
        std::visit(
            [&](const auto& data) {
              using T = std::decay_t<decltype(data)>;
              const auto set_bit = [&](std::uint32_t index) {
                if (index < locals) out[index >> 6] |= std::uint64_t{1} << (index & 63);
              };
              if constexpr (std::is_same_v<T, mir::AssignStmt>) {
                if (data.place.local.valid()) set_bit(data.place.local.value());
              } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
                if (data.place.local.valid()) set_bit(data.place.local.value());
              } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
                if (data.has_destination && data.destination.local.valid()) {
                  set_bit(data.destination.local.value());
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
                if (data.has_destination && data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
                if (data.has_destination && data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::LockEnterStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt> ||
                                   std::is_same_v<T, mir::DynamicCastStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::TaskSpawnStmt> ||
                                   std::is_same_v<T, mir::ThreadSpawnStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::AtomicStmt>) {
                if (data.has_destination && data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::TaskListCreateStmt>) {
                if (data.destination.valid()) set_bit(data.destination.value());
              } else if constexpr (std::is_same_v<T, mir::TaskListSpawnStmt>) {
                if (data.destination.valid()) set_bit(data.destination.value());
              } else if constexpr (std::is_same_v<T, mir::TaskListJoinStmt>) {
                if (data.exception_type.valid()) set_bit(data.exception_type.value());
                if (data.exception_payload.valid()) set_bit(data.exception_payload.value());
              } else if constexpr (std::is_same_v<T, mir::TaskJoinStmt>) {
                if (data.exception_type.valid()) {
                  set_bit(data.exception_type.value());
                }
                if (data.exception_payload.valid()) {
                  set_bit(data.exception_payload.value());
                }
              } else if constexpr (std::is_same_v<T, mir::TaskExceptionPresentStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
              } else if constexpr (std::is_same_v<T, mir::AllocateStmt> ||
                                   std::is_same_v<T, mir::MakeDynamicStmt> ||
                                   std::is_same_v<T, mir::TypeInfoQueryStmt> ||
                                   std::is_same_v<T, mir::DynamicLengthStmt> ||
                                   std::is_same_v<T, mir::ArrayElementAddressStmt> ||
                                   std::is_same_v<T, mir::ExceptionPendingStmt> ||
                                   std::is_same_v<T, mir::CatchMatchStmt> ||
                                   std::is_same_v<T, mir::CatchBindStmt> ||
                                   std::is_same_v<T, mir::LandingPadStmt>) {
                if (data.destination.valid()) {
                  set_bit(data.destination.value());
                }
                if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
                  if (data.value_destination.valid()) {
                    set_bit(data.value_destination.value());
                  }
                  if (data.tag_destination.valid()) {
                    set_bit(data.tag_destination.value());
                  }
                }
              }},
              statement.data);
      }
      const std::uint32_t out_id = intern(out);
      if (out_id != out_ids[b]) {
        out_ids[b] = out_id;
        for (std::size_t succ : successors[b]) {
          if (!queued[succ]) {
            queued[succ] = true;
            worklist.push_back(succ);
          }
        }
      }
    }

    for (std::size_t b = 0; b < blocks; ++b) {
      InitBits initialized(locals, pool[in_ids[b]]);
      const mir::BasicBlock& block = function.blocks[b];
      for (const mir::Stmt& statement : block.stmts) {
        std::visit(
            [&](const auto& data) {
              using T = std::decay_t<decltype(data)>;
              if constexpr (std::is_same_v<T, mir::AssignStmt>) {
                check_rvalue_initialized(function, function_index, b, data.rvalue, initialized);
                check_place_initialized(function, function_index, b, data.place, initialized,
                                        false);
                if (data.place.local.valid()) initialized[data.place.local.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
                check_place_initialized(function, function_index, b, data.place, initialized,
                                        false);
                if (data.place.local.valid()) initialized[data.place.local.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
                check_operand_initialized(function, function_index, b, data.index, initialized);
              } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
                check_operand_initialized(function, function_index, b, data.value, initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::LockEnterStmt>) {
                check_operand_initialized(function, function_index, b, data.value, initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::LockExitStmt>) {
                check_operand_initialized(function, function_index, b, data.value, initialized);
              } else if constexpr (std::is_same_v<T, mir::BorrowReleaseStmt> ||
                                   std::is_same_v<T, mir::BorrowCheckStmt> ||
                                   std::is_same_v<T, mir::TagCheckStmt>) {
                check_operand_initialized(function, function_index, b, data.value, initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
                check_operand_initialized(function, function_index, b, data.pointer, initialized);
              } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
                check_operand_initialized(function, function_index, b, data.weak, initialized);
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
                if (data.receiver.valid() &&
                    data.receiver.value() < function.locals.size()) {
                  check_operand_initialized(
                      function, function_index, b,
                      mir::Operand{function.locals[data.receiver.value()].type,
                                   mir::Place{data.receiver, {}}},
                      initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
                if (data.receiver.valid() &&
                    data.receiver.value() < function.locals.size()) {
                  check_operand_initialized(
                      function, function_index, b,
                      mir::Operand{function.locals[data.receiver.value()].type,
                                   mir::Place{data.receiver, {}}},
                      initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
                for (const mir::Operand& arg : data.args) {
                  check_operand_initialized(function, function_index, b, arg, initialized);
                }
                if (data.has_destination && data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::RaiseExceptionStmt>) {
                for (const mir::Operand& argument : data.message_args) {
                  check_operand_initialized(function, function_index, b, argument,
                                            initialized);
                }
              } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt> ||
                                   std::is_same_v<T, mir::UncaughtCheckStmt> ||
                                   std::is_same_v<T, mir::TerminateStmt>) {
                // No local effects.
              } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
                // Reads the saved bool; no local effects.
              } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
                if (data.value.valid()) initialized[data.value.value()] = true;
                if (data.tag.valid()) initialized[data.tag.value()] = true;
                if (data.message.valid()) initialized[data.message.value()] = true;
                if (data.message_len.valid()) initialized[data.message_len.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
                // Reads the saved slots; no local effects.
              } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
                if (!data.rethrow) {
                  check_operand_initialized(function, function_index, b, data.value,
                                            initialized);
                } else if (data.raw_value.valid()) {
                  if (data.raw_value.value() < initialized.size() &&
                      !initialized[data.raw_value.value()]) {
                    fail("rethrow: raw value slot is uninitialized");
                  }
                  if (data.tag_from_local && data.tag_local.valid() &&
                      data.tag_local.value() < initialized.size() &&
                      !initialized[data.tag_local.value()]) {
                    fail("rethrow: tag slot is uninitialized");
                  }
                }
              } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt> ||
                                   std::is_same_v<T, mir::CatchBindStmt> ||
                                   std::is_same_v<T, mir::LandingPadStmt>) {
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
                if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
                  if (data.value_destination.valid()) {
                    initialized[data.value_destination.value()] = true;
                  }
                  if (data.tag_destination.valid()) {
                    initialized[data.tag_destination.value()] = true;
                  }
                }
              } else if constexpr (std::is_same_v<T, mir::ResumeStmt> ||
                                   std::is_same_v<T, mir::EndCatchStmt>) {
                if (data.exception.valid() && data.exception.value() < initialized.size() &&
                    !initialized[data.exception.value()]) {
                  fail("exception control: exception slot is uninitialized");
                }
              } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
                check_operand_initialized(function, function_index, b, data.left,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.right,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
                for (const mir::Operand& capture : data.captures) {
                  check_operand_initialized(function, function_index, b, capture,
                                            initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
                check_operand_initialized(function, function_index, b, data.length,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::SetArrayLengthStmt>) {
                check_operand_initialized(function, function_index, b, data.array,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.length,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
                check_operand_initialized(function, function_index, b, data.array,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.index,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
                check_operand_initialized(function, function_index, b, data.callee,
                                          initialized);
                for (const mir::Operand& arg : data.args) {
                  check_operand_initialized(function, function_index, b, arg, initialized);
                }
                if (data.has_destination && data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                                   std::is_same_v<T, mir::ReleaseStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
                check_operand_initialized(function, function_index, b, data.lhs,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.rhs,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckEnumValueStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::TaskSpawnStmt> ||
                                   std::is_same_v<T, mir::ThreadSpawnStmt>) {
                check_operand_initialized(function, function_index, b, data.delegate,
                                          initialized);
                if constexpr (std::is_same_v<T, mir::TaskSpawnStmt>) {
                  check_operand_initialized(function, function_index, b, data.stack_bytes,
                                            initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::AtomicStmt>) {
                if (data.address.type.valid()) {
                  check_operand_initialized(function, function_index, b, data.address,
                                            initialized);
                }
                if (data.value.type.valid()) {
                  check_operand_initialized(function, function_index, b, data.value,
                                            initialized);
                }
                if (data.has_expected) {
                  check_place_initialized(function, function_index, b, data.expected,
                                          initialized, false);
                }
                if (data.has_destination && data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::TaskPendingRethrowStmt>) {
                check_operand_initialized(function, function_index, b,
                                          data.type_descriptor, initialized);
                check_operand_initialized(function, function_index, b, data.payload,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::TaskListCreateStmt>) {
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::TaskListSpawnStmt>) {
                check_operand_initialized(function, function_index, b, data.list,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.delegate,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::TaskListJoinStmt>) {
                check_operand_initialized(function, function_index, b, data.list,
                                          initialized);
                if (data.exception_type.valid()) {
                  initialized[data.exception_type.value()] = true;
                }
                if (data.exception_payload.valid()) {
                  initialized[data.exception_payload.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::TaskJoinStmt>) {
                check_operand_initialized(function, function_index, b, data.handle,
                                          initialized);
                if (data.exception_type.valid()) {
                  initialized[data.exception_type.value()] = true;
                }
                if (data.exception_payload.valid()) {
                  initialized[data.exception_payload.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::TaskExceptionPresentStmt>) {
                check_operand_initialized(function, function_index, b, data.payload,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::TaskBoundaryCaptureStmt>) {
                check_operand_initialized(function, function_index, b, data.binding,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::ThrowTransferredStmt>) {
                check_operand_initialized(function, function_index, b,
                                          data.type_descriptor, initialized);
                check_operand_initialized(function, function_index, b, data.payload,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::StackCheckStmt>) {
                // No operands or destinations.
              } else if constexpr (std::is_same_v<T, mir::TypeInfoQueryStmt>) {
                if (data.receiver.valid() &&
                    data.receiver.value() < function.locals.size()) {
                  check_operand_initialized(
                      function, function_index, b,
                      mir::Operand{function.locals[data.receiver.value()].type,
                                   mir::Place{data.receiver, {}}},
                      initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else {
                for (const mir::Operand& arg : data.args) {
                  check_operand_initialized(function, function_index, b, arg, initialized);
                }
                if (data.has_destination && data.destination.local.valid()) {
                  initialized[data.destination.local.value()] = true;
                }
              }
            },
            statement.data);
        if (!error_.empty()) return;
      }

      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              check_operand_initialized(function, function_index, b, terminator.condition,
                                        initialized);
            } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
              if (terminator.has_value) {
                check_operand_initialized(function, function_index, b, terminator.value,
                                          initialized);
              }
            }
          },
          *block.terminator);
      if (!error_.empty()) return;
    }
  }


  void Verifier::verify_borrow_guards(const mir::MirFunction& function, std::size_t function_index) {
    const std::size_t blocks = function.blocks.size();
    const std::size_t locals = function.locals.size();
    if (blocks == 0) return;
    bool has_guard = false;
    for (const mir::MirLocal& local : function.locals) {
      if (local.is_borrow_guard) {
        has_guard = true;
        break;
      }
    }
    if (!has_guard) return;

    const auto for_fail_target = [&](const mir::Stmt& statement, auto&& apply) {
      std::visit(
          [&](const auto& data) {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
              apply(data.fail);
              if (data.overflow_fail.valid()) apply(data.overflow_fail);
            } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt> ||
                          std::is_same_v<T, mir::CheckNullStmt> ||
                          std::is_same_v<T, mir::CheckFloatToIntStmt> ||
                          std::is_same_v<T, mir::CheckEnumValueStmt> ||
                          std::is_same_v<T, mir::BorrowCheckStmt> ||
                          std::is_same_v<T, mir::TagCheckStmt> ||
                          std::is_same_v<T, mir::DynamicCastStmt>) {
              apply(data.fail);
            } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
              if (data.throwing) apply(data.fail);
            } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
              apply(data.arithmetic_fail);
              apply(data.oom_fail);
            } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
              apply(data.oom_fail);
            }
          },
          statement.data);
    };

    std::vector<std::vector<BlockId>> successors(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      const auto add_from = [&](BlockId target) {
        if (target.valid() && target.value() < blocks) {
          successors[b].push_back(target);
        }
      };
      for (const mir::Stmt& statement : function.blocks[b].stmts) {
        for_fail_target(statement, add_from);
      }
      if (!function.blocks[b].terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              add_from(terminator.target);
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              add_from(terminator.then_block);
              add_from(terminator.else_block);
            }
          },
          *function.blocks[b].terminator);
    }

    std::vector<bool> reachable(blocks, false);
    reachable[function.entry.value()] = true;
    std::vector<std::uint32_t> worklist{function.entry.value()};
    while (!worklist.empty()) {
      const std::uint32_t b = worklist.back();
      worklist.pop_back();
      if (b >= blocks) continue;
      for (BlockId next : successors[b]) {
        if (next.value() >= blocks || reachable[next.value()]) continue;
        reachable[next.value()] = true;
        worklist.push_back(next.value());
      }
    }

    std::vector<std::vector<bool>> in_maybe(blocks, std::vector<bool>(locals, false));
    std::vector<bool> queued(blocks, false);
    std::vector<std::size_t> guard_worklist;
    const auto enqueue_block = [&](BlockId target) {
      if (!target.valid() || target.value() >= blocks || !reachable[target.value()]) return;
      if (!queued[target.value()]) {
        queued[target.value()] = true;
        guard_worklist.push_back(target.value());
      }
    };
    const auto merge = [&](BlockId target, const std::vector<bool>& state) {
      if (!target.valid() || target.value() >= blocks || !reachable[target.value()]) return;
      std::vector<bool>& target_state = in_maybe[target.value()];
      bool grew = false;
      for (std::size_t i = 0; i < locals; ++i) {
        if (state[i] && !target_state[i]) {
          target_state[i] = true;
          grew = true;
        }
      }
      if (grew) enqueue_block(target);
    };
    // Seed every reachable block: a guard may be acquired locally in a block whose entry
    // state has no active bits, so propagation cannot rely on a changed entry state alone.
    for (std::size_t b = 0; b < blocks; ++b) {
      if (reachable[b]) enqueue_block(BlockId{static_cast<std::uint32_t>(b)});
    }
    std::size_t guard_head = 0;
    std::size_t guard_iterations = 0;
    while (guard_head < guard_worklist.size()) {
      const std::size_t b = guard_worklist[guard_head++];
      queued[b] = false;
      const std::uint64_t guard_budget =
          static_cast<std::uint64_t>(blocks) *
              (static_cast<std::uint64_t>(locals) + 1) * 8 +
          1024;
      if (++guard_iterations > guard_budget) {
        fail("function " + std::to_string(function_index) +
             ": borrow guard analysis did not converge");
        return;
      }
      std::vector<bool> state = in_maybe[b];
      for (const mir::Stmt& statement : function.blocks[b].stmts) {
        for_fail_target(statement, [&](BlockId target) { merge(target, state); });
        if (const auto* acquire =
                std::get_if<mir::BorrowAcquireStmt>(&statement.data)) {
          if (acquire->destination.valid() &&
              acquire->destination.value() < locals) {
            state[acquire->destination.value()] = true;
          }
        } else if (const auto* release =
                       std::get_if<mir::BorrowReleaseStmt>(&statement.data)) {
          const auto* place = std::get_if<mir::Place>(&release->value.value);
          if (place != nullptr && place->projections.empty() &&
              place->local.valid() && place->local.value() < locals) {
            state[place->local.value()] = false;
          }
        }
      }
      if (!function.blocks[b].terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              merge(terminator.target, state);
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              merge(terminator.then_block, state);
              merge(terminator.else_block, state);
            }
          },
          *function.blocks[b].terminator);
    }

    for (std::size_t b = 0; b < blocks; ++b) {
      if (!reachable[b]) continue;
      std::vector<bool> state = in_maybe[b];
      for (const mir::Stmt& statement : function.blocks[b].stmts) {
        if (const auto* acquire =
                std::get_if<mir::BorrowAcquireStmt>(&statement.data)) {
          if (!acquire->destination.valid() ||
              acquire->destination.value() >= locals) {
            continue;
          }
          if (state[acquire->destination.value()]) {
            fail("function " + std::to_string(function_index) + ", block " +
                 std::to_string(b) + ": borrow guard acquired twice");
            return;
          }
          state[acquire->destination.value()] = true;
        } else if (const auto* release =
                       std::get_if<mir::BorrowReleaseStmt>(&statement.data)) {
          const auto* place = std::get_if<mir::Place>(&release->value.value);
          if (place == nullptr || !place->projections.empty() ||
              !place->local.valid() || place->local.value() >= locals ||
              !function.locals[place->local.value()].is_borrow_guard) {
            continue;
          }
          // Releasing an inactive guard is a defined no-op: the slot is null before the
          // acquire and after the release. Only an acquired-but-never-released guard is
          // unsafe; a release on an inactive slot is accepted.
          state[place->local.value()] = false;
        }
      }
      if (!function.blocks[b].terminator ||
          !std::holds_alternative<mir::ReturnTerminator>(
              *function.blocks[b].terminator)) {
        continue;
      }
      for (std::size_t i = 0; i < locals; ++i) {
        if (function.locals[i].is_borrow_guard && state[i]) {
          fail("function " + std::to_string(function_index) + ", block " +
               std::to_string(b) + ": borrow guard not released before return");
          return;
        }
      }
    }
  }


  void Verifier::check_place_initialized(const mir::MirFunction& /*function*/, std::size_t function_index,
                               std::size_t block_index, const mir::Place& place,
                               const InitBits& initialized, bool require_root) {
    if (require_root) {
      if (!place.local.valid() || place.local.value() >= initialized.size()) return;
      if (!initialized[place.local.value()]) {
        fail("function " + std::to_string(function_index) + ", block " +
             std::to_string(block_index) + ": read of uninitialized local " +
             std::to_string(place.local.value()));
        return;
      }
    }
    // Every projected index is read while the place is addressed, including write-only
    // destinations: `a[i] = v` must not use an uninitialized `i`.
    for (const mir::Projection& projection : place.projections) {
      if (!projection.index.valid()) continue;
      if (projection.index.value() >= initialized.size()) return;
      if (!initialized[projection.index.value()]) {
        fail("function " + std::to_string(function_index) + ", block " +
             std::to_string(block_index) + ": index local " +
             std::to_string(projection.index.value()) + " is uninitialized");
        return;
      }
    }
  }


  void Verifier::check_operand_initialized(const mir::MirFunction& function, std::size_t function_index,
                                 std::size_t block_index, const mir::Operand& operand,
                                 const InitBits& initialized) {
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr) return;
    check_place_initialized(function, function_index, block_index, *place, initialized, true);
  }


  void Verifier::check_rvalue_initialized(const mir::MirFunction& function, std::size_t function_index,
                                std::size_t block_index, const mir::Rvalue& rvalue,
                                const InitBits& initialized) {
    std::visit(
        [&](const auto& value) {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            check_operand_initialized(function, function_index, block_index, value, initialized);
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            check_operand_initialized(function, function_index, block_index, value.operand,
                                      initialized);
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            check_operand_initialized(function, function_index, block_index, value.lhs,
                                      initialized);
            check_operand_initialized(function, function_index, block_index, value.rhs,
                                      initialized);
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            check_place_initialized(function, function_index, block_index, value.place,
                                    initialized, true);
          } else if constexpr (std::is_same_v<T, mir::GlobalAddressRvalue> ||
                               std::is_same_v<T, mir::ExternGlobalRvalue> ||
                               std::is_same_v<T, mir::FunctionAddressRvalue> ||
                               std::is_same_v<T, mir::ZeroRvalue>) {
            // No operands to check.
          } else {
            check_operand_initialized(function, function_index, block_index, value.operand,
                                      initialized);
          }
        },
        rvalue);
  }

}  // namespace mir_verify_detail
}  // namespace muc
