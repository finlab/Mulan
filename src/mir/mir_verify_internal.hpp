// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the MIR verifier implementation class (declarations)
// not:       the verify_mir entry point (mir_verify.cpp) or method bodies (mir_verify_*.cpp)
// pass:      mir
// concept:   MIR verification internals

#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "mir/mir.hpp"
#include "mir/mir_verify.hpp"
#include "types/type_table.hpp"

namespace muc {
namespace mir_verify_detail {

class Verifier {
 public:
  // Bitset of locals for the initialization analysis. Copying a per-block state is a
  // memcpy of (locals+63)/64 words instead of re-testing one bit per local.
  class InitBits {
   public:
    class Ref {
     public:
      Ref(std::uint64_t& word, unsigned bit) : word_(word), bit_(bit) {}
      operator bool() const { return (word_ & (std::uint64_t{1} << bit_)) != 0; }
      Ref& operator=(bool value) {
        if (value) {
          word_ |= std::uint64_t{1} << bit_;
        } else {
          word_ &= ~(std::uint64_t{1} << bit_);
        }
        return *this;
      }
     private:
      std::uint64_t& word_;
      unsigned bit_;
    };
    InitBits() = default;
    InitBits(std::size_t count, const std::vector<std::uint64_t>& words)
        : count_(count), words_(words) {}
    InitBits(std::size_t count, std::vector<std::uint64_t>&& words)
        : count_(count), words_(std::move(words)) {}
    [[nodiscard]] std::size_t size() const { return count_; }
    [[nodiscard]] bool test(std::size_t index) const {
      return index < count_ && ((words_[index >> 6] >> (index & 63)) & 1) != 0;
    }
    [[nodiscard]] bool operator[](std::size_t index) const { return test(index); }
    Ref operator[](std::size_t index) {
      return Ref{words_[index >> 6], static_cast<unsigned>(index & 63)};
    }
   private:
    std::size_t count_ = 0;
    std::vector<std::uint64_t> words_;
  };

  Verifier(const mir::MirUnit& unit, const TypeTable& types,
           const std::unordered_set<std::uint32_t>* dtor_types, MirVerifyOptions options);
  std::optional<std::string> run();
  [[nodiscard]] Span failure_span() const { return failure_span_; }
  [[nodiscard]] bool failure_user_reported() const { return failure_user_reported_; }
 private:
  bool fail(std::string message);
  // A violation of a safety rule in user code: reported at `span` as a diagnostic.
  bool fail_user(Span span, std::string message);
  [[nodiscard]] std::optional<TypeId> local_type(const mir::MirFunction& function,
                                                 MirLocalId id) const;
  // Whether destroying a value of `type` must run user destructors somewhere inside it
  // (static arrays and variant payloads included). The type table cannot see user
  // destructors, so the lowering supplies the set of types that declare one.
  [[nodiscard]] bool contains_user_destructor(TypeId type) const;
  [[nodiscard]] bool release_needed(TypeId type) const;
  [[nodiscard]] std::optional<TypeId> place_type(const mir::MirFunction& function,
                                                 const mir::Place& place, const char* where);
  bool check_operand(const mir::MirFunction& function, const mir::Operand& operand,
                     const char* where, bool allow_void = false);
  // An unwind edge must be absent in pending mode and name a landing-pad block otherwise.
  bool check_unwind_edge(const mir::MirFunction& function, const mir::UnwindEdge& edge,
                         const char* where);
  bool rvalue_type(const mir::MirFunction& function, const mir::Rvalue& rvalue, TypeId* out,
                   const char* where);
  void verify_function(const mir::MirFunction& function, std::size_t index);
  // A runtime check that must execute before a guarded access in the same basic block.
  struct CheckKey {
    enum class Kind : std::uint8_t { Bounds, Null };
    Kind kind = Kind::Bounds;
    std::uint32_t root = 0;
    std::string path;
    std::uint32_t index = 0;
    bool operator<(const CheckKey& other) const {
      return std::tie(kind, root, path, index) <
             std::tie(other.kind, other.root, other.path, other.index);
    }
    bool operator==(const CheckKey& other) const {
      return std::tie(kind, root, path, index) ==
             std::tie(other.kind, other.root, other.path, other.index);
    }
  };
  struct PointerOrigin {
    std::uint32_t root = 0;
    std::uint64_t offset = 0;
    std::uint64_t capacity = 0;
    bool offset_known = false;
    bool capacity_known = false;
    bool operator==(const PointerOrigin&) const = default;
  };
  // The availability lattice is a bitset over the function's dense check-key ids.
  // Copying a state is then a few word copies instead of an RB-tree of string-bearing
  // keys: thousands of bounds checks in one function used to make every per-block and
  // per-edge state O(keys) memory (quadratic in total).
  class CheckKeyBits {
   public:
    CheckKeyBits() = default;
    explicit CheckKeyBits(std::size_t count) : words_((count + 63) / 64, 0) {}
    [[nodiscard]] static CheckKeyBits all(std::size_t count) {
      CheckKeyBits bits(count);
      for (std::uint64_t& word : bits.words_) word = ~std::uint64_t{0};
      if (!bits.words_.empty() && (count & 63) != 0) {
        bits.words_.back() = (std::uint64_t{1} << (count & 63)) - 1;
      }
      return bits;
    }
    [[nodiscard]] bool test(std::size_t id) const {
      const std::size_t word = id >> 6;
      return word < words_.size() && ((words_[word] >> (id & 63)) & 1) != 0;
    }
    void set(std::size_t id) {
      const std::size_t word = id >> 6;
      if (word >= words_.size()) words_.resize(word + 1, 0);
      words_[word] |= std::uint64_t{1} << (id & 63);
    }
    void reset(std::size_t id) {
      const std::size_t word = id >> 6;
      if (word < words_.size()) words_[word] &= ~(std::uint64_t{1} << (id & 63));
      trim();
    }
    // Keeps only bits also present in `other`.
    void intersect_with(const CheckKeyBits& other) {
      if (other.words_.size() < words_.size()) words_.resize(other.words_.size());
      for (std::size_t i = 0; i < words_.size(); ++i) words_[i] &= other.words_[i];
      trim();
    }
    // Clears every bit present in `other`.
    void and_not(const CheckKeyBits& other) {
      const std::size_t count = std::min(words_.size(), other.words_.size());
      for (std::size_t i = 0; i < count; ++i) words_[i] &= ~other.words_[i];
      trim();
    }
    [[nodiscard]] bool empty() const { return words_.empty(); }
    [[nodiscard]] std::size_t word_count() const { return words_.size(); }
    bool operator==(const CheckKeyBits& other) const { return words_ == other.words_; }
   private:
    // Trailing zero words are dropped so equal sets compare equal bit for bit.
    void trim() {
      while (!words_.empty() && words_.back() == 0) words_.pop_back();
    }
    std::vector<std::uint64_t> words_;
  };
  // The check-key universe of the function under `verify_check_order`: dense ids, and the
  // key ids a write to a local invalidates (its own root records, or a bounds index).
  struct CheckKeyTable {
    std::vector<CheckKey> keys;
    std::map<CheckKey, std::uint32_t> ids;
    std::vector<std::vector<std::uint32_t>> kill_lists;
    // For locals whose kill list is large (an array root can own every bounds key of its
    // accesses), the same ids as a mask: a kill is then one word-wise and-not instead of
    // one reset per key.
    std::map<std::uint32_t, CheckKeyBits> kill_masks;
  };
  struct CheckState {
    CheckKeyBits available;
    // Dynamic-length temp -> the array place it was read from.
    std::map<std::uint32_t, std::pair<std::uint32_t, std::string>> dynamic_lengths;
    // Integer locals assigned from a constant in this block (literal indices are in-range by
    // construction when the array length is static). A flat sorted vector: the state is
    // copied a lot, so contiguous entries beat one tree node per entry.
    std::vector<std::pair<std::uint32_t, std::uint64_t>> constants;
    // Pointer-typed locals whose address origin is known (address-of/copy/cast chains).
    std::map<std::uint32_t, PointerOrigin> origins;
    // Pointer-typed locals that are definitely null (null literal or cast of one).
    std::set<std::uint32_t> null_pointers;
  };
  static void append_projection_key(std::string& path, const mir::Projection& projection);
  [[nodiscard]] static std::string place_path(const mir::Place& place);
  [[nodiscard]] static std::optional<MirLocalId> simple_place_local(
      const mir::Operand& operand);
  // Best-effort projection type; a nullopt here means the type pass reports the error.
  [[nodiscard]] std::optional<TypeId> lenient_place_type(const mir::MirFunction& function,
                                                         const mir::Place& place) const;
  // Requires a prior check for every indexed projection and every class-handle dereference
  // in `place`. Unchecked statements (unsafe blocks/functions) are exempt. A static-array
  // index that is a non-negative constant below the length is safe by construction.
  bool require_place_checks(const mir::MirFunction& function, const mir::Place& place,
                            bool unsafe, const CheckState& state);
  template <class Fn>
  static void for_each_rvalue_place(const mir::Rvalue& rvalue, Fn&& fn) {
    const auto operand = [&](const mir::Operand& value) {
      if (const auto* place = std::get_if<mir::Place>(&value.value)) fn(*place);
    };
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            operand(data);
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            operand(data.operand);
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            operand(data.lhs);
            operand(data.rhs);
          } else if constexpr (std::is_same_v<T, mir::CastRvalue>) {
            operand(data.operand);
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            fn(data.place);
          }
        },
        rvalue);
  }
  template <class Fn>
  static void for_each_stmt_place(const mir::Stmt& statement, Fn&& fn) {
    const auto operand = [&](const mir::Operand& value) {
      if (const auto* place = std::get_if<mir::Place>(&value.value)) fn(*place);
    };
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            fn(data.place);
            for_each_rvalue_place(data.rvalue, fn);
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            fn(data.place);
          } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
            for (const mir::Operand& arg : data.args) operand(arg);
            if (data.has_destination) fn(data.destination);
          } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
            operand(data.index);
            if (data.has_dynamic_length) operand(data.length_operand);
          } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
            operand(data.pointer);
          } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
            operand(data.lhs);
            operand(data.rhs);
          } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::CheckEnumValueStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
            operand(data.weak);
          } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt> ||
                               std::is_same_v<T, mir::BorrowReleaseStmt> ||
                               std::is_same_v<T, mir::BorrowCheckStmt> ||
                               std::is_same_v<T, mir::LockEnterStmt> ||
                               std::is_same_v<T, mir::LockExitStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::TagCheckStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
            for (const mir::Operand& arg : data.args) operand(arg);
          } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
            operand(data.left);
            operand(data.right);
          } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            operand(data.length);
          } else if constexpr (std::is_same_v<T, mir::SetArrayLengthStmt>) {
            operand(data.array);
            operand(data.length);
          } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
            operand(data.array);
            operand(data.index);
          } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
            for (const mir::Operand& capture : data.captures) operand(capture);
          } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
            operand(data.callee);
            for (const mir::Operand& arg : data.args) operand(arg);
          } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                               std::is_same_v<T, mir::ReleaseStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
            if (!data.rethrow) operand(data.value);
          }
        },
        statement.data);
  }
  void kill_check_keys(std::uint32_t root, CheckState& state);
  void kill_invalidated(const mir::Stmt& statement, CheckState& state);
  using EdgeKey = std::pair<std::size_t, std::size_t>;
  static std::optional<CheckKey> bounds_key(const mir::CheckBoundsStmt& check);
  static std::optional<CheckKey> null_key(const mir::CheckNullStmt& check);
  // Key id of `key` in the current function's universe; nullopt for a key that no check
  // in the function establishes.
  [[nodiscard]] std::optional<std::uint32_t> check_key_id(const CheckKey& key) const;
  [[nodiscard]] bool check_key_available(const CheckState& state, const CheckKey& key) const;
  // Marks the key of a check statement as available when the key has a universe id.
  void mark_check_key(CheckState& state, const std::optional<CheckKey>& key) const;
  [[nodiscard]] static std::optional<std::uint64_t> constant_of(const CheckState& state,
                                                                std::uint32_t local);
  static void set_constant(CheckState& state, std::uint32_t local, std::uint64_t value);
  static void erase_constant(CheckState& state, std::uint32_t local);
  template <class Fn>
  static void for_each_fail_block(const mir::Stmt& statement, Fn&& fn) {
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
            fn(data.fail);
            if (data.overflow_fail.valid()) fn(data.overflow_fail);
          } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt> ||
                        std::is_same_v<T, mir::CheckNullStmt> ||
                        std::is_same_v<T, mir::StackCheckStmt> ||
                        std::is_same_v<T, mir::CheckFloatToIntStmt> ||
                        std::is_same_v<T, mir::CheckEnumValueStmt> ||
                        std::is_same_v<T, mir::TagCheckStmt> ||
                        std::is_same_v<T, mir::BorrowCheckStmt> ||
                        std::is_same_v<T, mir::DynamicCastStmt>) {
            fn(data.fail);
          } else if constexpr (std::is_same_v<T, mir::LockEnterStmt>) {
            fn(data.oom_fail);
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
            if (data.throwing) fn(data.fail);
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            fn(data.arithmetic_fail);
            fn(data.oom_fail);
          } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
            fn(data.oom_fail);
          }
        },
        statement.data);
  }
  // A direct integer assignment, a cast of one, or a bare copy of a known-constant local.
  static void apply_constant_assignment(const mir::Stmt& statement, CheckState& state);
  [[nodiscard]] std::uint64_t type_bytes(TypeId type) const;
  // The address origin of `&place`: the root local, the byte offset, and how many bytes from
  // that address remain inside the addressed place. Dynamic indices and pointer dereferences
  // make the origin unknown (nullopt); they are not needed for the ref/mem checks today.
  [[nodiscard]] std::optional<PointerOrigin> pointer_origin_for_place(
      const mir::MirFunction& function, const mir::Place& place,
      const CheckState& state) const;
  void apply_pointer_origin(const mir::MirFunction& function, const mir::Stmt& statement,
                            CheckState& state);
  [[nodiscard]] std::optional<std::uint64_t> constant_value(
      const CheckState& state, const mir::Operand& operand) const;
  [[nodiscard]] static std::optional<std::uint32_t> pointer_local(
      const mir::Operand& operand);
  [[nodiscard]] std::optional<std::uint32_t> origin_alignment(
      const mir::MirFunction& function, const PointerOrigin& origin) const;
  // Byte-range rules for the recognized C memory operations: destination/source capacity for
  // constant lengths, memcpy overlap, and null pointers. These are memory-safety errors even
  // in unsafe code, so the unsafe flag does not exempt them.
  bool check_mem_intrinsic(const mir::CallStmt& call, Span span,
                           const CheckState& state);
  // Ref arguments must bind a naturally aligned place: the callee may read or write through
  // the reference without an unsafe block. Unsafe call sites take responsibility.
  bool check_ref_alignment(const mir::MirFunction& function, const mir::CallStmt& call,
                           bool unsafe, const CheckState& state);
  // The availability state after one statement: killed keys, then the keys it establishes.
  CheckState simulate_out(const mir::MirFunction& function, const mir::Stmt& statement,
                          CheckState state);
  static bool same_flow_state(const CheckState& left, const CheckState& right);
  static CheckState join_flow_states(const CheckState& left, const CheckState& right);
  // Cross-block must analysis: a bounds/null check is available at a use only when every
  // path from the entry establishes it and no write to the guarded root or index kills it.
  // Fail edges carry the state at the failing check. A block without predecessors (dead
  // code) starts from the universal set, so it can never authorize a use by itself.
  void verify_check_order(const mir::MirFunction& function, std::size_t function_index);
  // Per-block verification with the computed entry state. Constants and dynamic-length
  // definitions are block-local: lowering materializes them immediately before their check.
  void verify_block_check_order(const mir::MirFunction& function, std::size_t function_index,
                                std::size_t block_index, const CheckState& in_state);
  bool check_policy(mir::CheckPolicy policy, bool unsafe, const char* where);
  bool check_fail_block(const mir::MirFunction& function, BlockId fail_block, TypeId expected,
                        const char* where);
  void verify_block(const mir::MirFunction& function, std::size_t function_index,
                    const mir::BasicBlock& block);
  void verify_initialization(const mir::MirFunction& function, std::size_t function_index,
                             const std::vector<bool>& is_param);
  // May-analysis over the CFG: every borrow guard acquired on any path must be released
  // before that path reaches a return, and a guard may not be acquired while already active.
  // Edge-state may-analysis over the CFG. A failing check branches before the rest of its
  // block runs, so each fail edge is recorded with the guard state at that check, not the
  // block-end state. Every guard acquired on a path must be released before a return.
  void verify_borrow_guards(const mir::MirFunction& function, std::size_t function_index);
  void check_place_initialized(const mir::MirFunction& /*function*/, std::size_t function_index,
                               std::size_t block_index, const mir::Place& place,
                               const InitBits& initialized, bool require_root);
  void check_operand_initialized(const mir::MirFunction& function, std::size_t function_index,
                                 std::size_t block_index, const mir::Operand& operand,
                                 const InitBits& initialized);
  void check_rvalue_initialized(const mir::MirFunction& function, std::size_t function_index,
                                std::size_t block_index, const mir::Rvalue& rvalue,
                                const InitBits& initialized);
  const mir::MirUnit& unit_;
  const TypeTable& types_;
  const std::unordered_set<std::uint32_t>* dtor_types_;
  // Non-null only while verify_check_order runs for the current function.
  const CheckKeyTable* check_keys_ = nullptr;
  MirVerifyOptions options_;
  std::string error_;
  Span failure_span_;
  bool failure_user_reported_ = false;
};

}  // namespace mir_verify_detail
}  // namespace muc
