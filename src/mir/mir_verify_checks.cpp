// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      runtime-check ordering and pointer-origin reasoning
// not:       type and initialization rules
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
#include <utility>
#include <variant>
#include <vector>

namespace muc {
namespace mir_verify_detail {

  void Verifier::kill_check_keys(std::uint32_t root, Verifier::CheckState& state) {
    // The kill list holds every universe key rooted at this local, plus the bounds keys
    // that index through it.
    if (check_keys_ != nullptr && root < check_keys_->kill_lists.size()) {
      const auto mask = check_keys_->kill_masks.find(root);
      if (mask != check_keys_->kill_masks.end()) {
        state.available.and_not(mask->second);
      } else {
        for (const std::uint32_t id : check_keys_->kill_lists[root]) state.available.reset(id);
      }
    }
    state.dynamic_lengths.erase(root);
    for (auto it = state.dynamic_lengths.begin(); it != state.dynamic_lengths.end();) {
      if (it->second.first == root) {
        it = state.dynamic_lengths.erase(it);
      } else {
        ++it;
      }
    }
    erase_constant(state, root);
    state.origins.erase(root);
    state.null_pointers.erase(root);
  }


  void Verifier::kill_invalidated(const mir::Stmt& statement, Verifier::CheckState& state) {
    const auto kill = [&](MirLocalId id) {
      if (id.valid()) kill_check_keys(id.value(), state);
    };
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            kill(data.place.local);
            if (const auto* address = std::get_if<mir::AddressRvalue>(&data.rvalue)) {
              kill(address->place.local);
            }
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            kill(data.place.local);
          } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
            if (data.has_destination) kill(data.destination.local);
          } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt> ||
                               std::is_same_v<T, mir::IndirectCallStmt>) {
            if (data.has_destination) kill(data.destination);
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt> ||
                               std::is_same_v<T, mir::BorrowAcquireStmt> ||
                               std::is_same_v<T, mir::AllocateStmt> ||
                               std::is_same_v<T, mir::MakeDynamicStmt> ||
                               std::is_same_v<T, mir::ExceptionPendingStmt> ||
                               std::is_same_v<T, mir::CatchMatchStmt> ||
                               std::is_same_v<T, mir::CatchBindStmt> ||
                               std::is_same_v<T, mir::DynamicUpcastStmt> ||
                               std::is_same_v<T, mir::DynamicIsStmt> ||
                               std::is_same_v<T, mir::DynamicCastStmt> ||
                               std::is_same_v<T, mir::NewArrayStmt> ||
                               std::is_same_v<T, mir::ArrayElementAddressStmt> ||
                               std::is_same_v<T, mir::MakeCapturingDelegateStmt> ||
                               std::is_same_v<T, mir::MakeDelegateStmt> ||
                               std::is_same_v<T, mir::DynamicLengthStmt> ||
                               std::is_same_v<T, mir::TypeInfoQueryStmt>) {
            kill(data.destination);
            if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
              kill(data.value_destination);
              kill(data.tag_destination);
            }
          } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
            kill(data.value);
            kill(data.tag);
            kill(data.message);
            kill(data.message_len);
          }
        },
        statement.data);
  }


  std::optional<Verifier::CheckKey> Verifier::bounds_key(const mir::CheckBoundsStmt& check) {
    const std::optional<MirLocalId> index = simple_place_local(check.index);
    if (!index.has_value() || !check.array.local.valid()) return std::nullopt;
    return CheckKey{CheckKey::Kind::Bounds, check.array.local.value(),
                    place_path(check.array), index->value()};
  }


  std::optional<Verifier::CheckKey> Verifier::null_key(const mir::CheckNullStmt& check) {
    const auto* place = std::get_if<mir::Place>(&check.pointer.value);
    if (place == nullptr) return std::nullopt;
    return CheckKey{CheckKey::Kind::Null, place->local.value(), place_path(*place), ~0u};
  }


  std::optional<std::uint32_t> Verifier::check_key_id(const CheckKey& key) const {
    if (check_keys_ == nullptr) return std::nullopt;
    const auto found = check_keys_->ids.find(key);
    if (found == check_keys_->ids.end()) return std::nullopt;
    return found->second;
  }


  bool Verifier::check_key_available(const CheckState& state, const CheckKey& key) const {
    const std::optional<std::uint32_t> id = check_key_id(key);
    return id.has_value() && state.available.test(*id);
  }


  void Verifier::mark_check_key(CheckState& state, const std::optional<CheckKey>& key) const {
    if (!key.has_value()) return;
    const std::optional<std::uint32_t> id = check_key_id(*key);
    if (id.has_value()) state.available.set(*id);
  }


  std::optional<std::uint64_t> Verifier::constant_of(const CheckState& state,
                                                     std::uint32_t local) {
    const auto& constants = state.constants;
    const auto it = std::lower_bound(
        constants.begin(), constants.end(), local,
        [](const std::pair<std::uint32_t, std::uint64_t>& entry, std::uint32_t key) {
          return entry.first < key;
        });
    if (it == constants.end() || it->first != local) return std::nullopt;
    return it->second;
  }


  void Verifier::set_constant(CheckState& state, std::uint32_t local, std::uint64_t value) {
    auto& constants = state.constants;
    const auto it = std::lower_bound(
        constants.begin(), constants.end(), local,
        [](const std::pair<std::uint32_t, std::uint64_t>& entry, std::uint32_t key) {
          return entry.first < key;
        });
    if (it != constants.end() && it->first == local) {
      it->second = value;
    } else {
      constants.insert(it, {local, value});
    }
  }


  void Verifier::erase_constant(CheckState& state, std::uint32_t local) {
    auto& constants = state.constants;
    const auto it = std::lower_bound(
        constants.begin(), constants.end(), local,
        [](const std::pair<std::uint32_t, std::uint64_t>& entry, std::uint32_t key) {
          return entry.first < key;
        });
    if (it != constants.end() && it->first == local) constants.erase(it);
  }


  void Verifier::apply_constant_assignment(const mir::Stmt& statement, Verifier::CheckState& state) {
    const auto* assign = std::get_if<mir::AssignStmt>(&statement.data);
    if (assign == nullptr || !assign->place.projections.empty() ||
        !assign->place.local.valid()) {
      return;
    }
    const std::uint32_t local = assign->place.local.value();
    const auto from_operand = [&](const mir::Operand& operand) {
      if (const auto* constant = std::get_if<mir::IntConstant>(&operand.value)) {
        set_constant(state, local, constant->value);
        return;
      }
      if (const auto* place = std::get_if<mir::Place>(&operand.value);
          place != nullptr && place->projections.empty()) {
        if (const auto value = constant_of(state, place->local.value());
            value.has_value()) {
          set_constant(state, local, *value);
        }
      }
    };
    if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
      from_operand(*operand);
    } else if (const auto* cast = std::get_if<mir::CastRvalue>(&assign->rvalue)) {
      from_operand(cast->operand);
    }
  }


  [[nodiscard]] std::optional<Verifier::PointerOrigin> Verifier::pointer_origin_for_place(
      const mir::MirFunction& function, const mir::Place& place,
      const Verifier::CheckState& state) const {
    const std::optional<TypeId> start = local_type(function, place.local);
    if (!start.has_value() || !types_.valid(*start)) return std::nullopt;
    TypeId type = *start;
    const TypeKind root_kind = types_.kind(type);
    if (root_kind == TypeKind::Class || root_kind == TypeKind::Interface ||
        root_kind == TypeKind::DynamicInterface || root_kind == TypeKind::Delegate ||
        root_kind == TypeKind::Weak || root_kind == TypeKind::DynamicArray) {
      return std::nullopt;
    }
    PointerOrigin origin;
    origin.root = place.local.value();
    origin.offset = 0;
    origin.offset_known = true;
    origin.capacity = type_bytes(type);
    origin.capacity_known = origin.capacity > 0;
    for (const mir::Projection& projection : place.projections) {
      switch (projection.kind) {
        case mir::Projection::Kind::Field: {
          const TypeKind kind = types_.kind(type);
          if (kind == TypeKind::Class || kind == TypeKind::Interface ||
              kind == TypeKind::DynamicInterface ||
              projection.field >= types_.info(type).fields.size()) {
            return std::nullopt;
          }
          if (kind != TypeKind::Struct && kind != TypeKind::Union) return std::nullopt;
          const StructField& field = types_.info(type).fields[projection.field];
          origin.offset += field.offset;
          type = field.type;
          origin.capacity = type_bytes(type);
          origin.capacity_known = origin.capacity > 0;
          break;
        }
        case mir::Projection::Kind::Index: {
          if (types_.kind(type) != TypeKind::Array) return std::nullopt;
          const TypeId element = types_.info(type).element;
          const std::uint64_t element_bytes = type_bytes(element);
          const std::optional<std::uint64_t> constant =
              constant_of(state, projection.index.value());
          if (!constant.has_value() || element_bytes == 0) {
            origin.offset_known = false;
            origin.capacity_known = false;
            type = element;
            break;
          }
          const std::int64_t index = static_cast<std::int64_t>(*constant);
          const std::uint64_t length = types_.info(type).length;
          if (index < 0 || static_cast<std::uint64_t>(index) >= length) return std::nullopt;
          origin.offset += static_cast<std::uint64_t>(index) * element_bytes;
          origin.capacity = (length - static_cast<std::uint64_t>(index)) * element_bytes;
          origin.capacity_known = origin.capacity > 0;
          type = element;
          break;
        }
        case mir::Projection::Kind::VariantTag:
          type = types_.int_type();
          origin.capacity = type_bytes(type);
          origin.capacity_known = origin.capacity > 0;
          break;
        case mir::Projection::Kind::VariantPayload: {
          if (types_.kind(type) != TypeKind::Variant) return std::nullopt;
          const TypeInfo& info = types_.info(type);
          if (projection.field >= info.alternatives.size() ||
              projection.payload_index >=
                  info.alternatives[projection.field].payload.size()) {
            return std::nullopt;
          }
          origin.offset += info.payload_offset;
          type = info.alternatives[projection.field].payload[projection.payload_index];
          origin.capacity = type_bytes(type);
          origin.capacity_known = origin.capacity > 0;
          break;
        }
        case mir::Projection::Kind::DynamicIndex:
        case mir::Projection::Kind::Deref:
        case mir::Projection::Kind::PtrIndex:
          return std::nullopt;
      }
    }
    return origin;
  }


  void Verifier::apply_pointer_origin(const mir::MirFunction& function, const mir::Stmt& statement,
                            Verifier::CheckState& state) {
    const auto* assign = std::get_if<mir::AssignStmt>(&statement.data);
    if (assign == nullptr || !assign->place.projections.empty() ||
        !assign->place.local.valid()) {
      return;
    }
    const std::optional<TypeId> target = local_type(function, assign->place.local);
    if (!target.has_value() || !types_.valid(*target) ||
        (!types_.is_pointer(*target) && !types_.is_function_pointer(*target))) {
      return;
    }
    std::optional<PointerOrigin> origin;
    std::optional<bool> known_null;
    const auto null_from = [&](const mir::Operand& operand) -> std::optional<bool> {
      if (std::holds_alternative<mir::NullConstant>(operand.value)) return true;
      if (const auto* place = std::get_if<mir::Place>(&operand.value);
          place != nullptr && place->projections.empty() &&
          state.null_pointers.contains(place->local.value())) {
        return true;
      }
      return std::nullopt;
    };
    if (const auto* address = std::get_if<mir::AddressRvalue>(&assign->rvalue)) {
      origin = pointer_origin_for_place(function, address->place, state);
    } else if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
      known_null = null_from(*operand);
      if (const auto* place = std::get_if<mir::Place>(&operand->value);
          place != nullptr && place->projections.empty()) {
        const auto found = state.origins.find(place->local.value());
        if (found != state.origins.end()) origin = found->second;
      }
    } else if (const auto* cast = std::get_if<mir::CastRvalue>(&assign->rvalue)) {
      known_null = null_from(cast->operand);
      if (const auto* place = std::get_if<mir::Place>(&cast->operand.value);
          place != nullptr && place->projections.empty()) {
        const auto found = state.origins.find(place->local.value());
        if (found != state.origins.end()) origin = found->second;
      }
    }
    if (origin.has_value()) {
      state.origins[assign->place.local.value()] = *origin;
    } else {
      state.origins.erase(assign->place.local.value());
    }
    if (known_null.value_or(false)) {
      state.null_pointers.insert(assign->place.local.value());
    } else {
      state.null_pointers.erase(assign->place.local.value());
    }
  }


  [[nodiscard]] std::optional<std::uint64_t> Verifier::constant_value(
      const Verifier::CheckState& state, const mir::Operand& operand) const {
    if (const auto* constant = std::get_if<mir::IntConstant>(&operand.value)) {
      return constant->value;
    }
    if (const auto* place = std::get_if<mir::Place>(&operand.value);
        place != nullptr && place->projections.empty()) {
      return constant_of(state, place->local.value());
    }
    return std::nullopt;
  }


  [[nodiscard]] std::optional<std::uint32_t> Verifier::pointer_local(
      const mir::Operand& operand) {
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr || !place->projections.empty() || !place->local.valid()) {
      return std::nullopt;
    }
    return place->local.value();
  }


  [[nodiscard]] std::optional<std::uint32_t> Verifier::origin_alignment(
      const mir::MirFunction& function, const Verifier::PointerOrigin& origin) const {
    if (!origin.offset_known) return std::nullopt;
    const std::optional<TypeId> type = local_type(function, MirLocalId{origin.root});
    if (!type.has_value() || !types_.valid(*type)) return std::nullopt;
    const std::uint64_t alignment =
        std::gcd<std::uint64_t>(types_.info(*type).align, origin.offset);
    return static_cast<std::uint32_t>(alignment);
  }


  bool Verifier::check_mem_intrinsic(const mir::CallStmt& call, Span span,
                                     const Verifier::CheckState& state) {
    if (call.mem == mir::MemIntrinsic::None) return true;
    if (!call.callee.valid() || call.callee.value() >= unit_.functions.size()) {
      return fail("mem intrinsic: callee out of range");
    }
    const mir::MirFunction& callee = unit_.functions[call.callee.value()];
    if (!callee.is_extern || call.args.size() != 3) {
      return fail("mem intrinsic: expected an extern call with three arguments");
    }
    const auto pointer = [&](const mir::Operand& arg) {
      return types_.is_pointer(arg.type) || types_.is_null(arg.type);
    };
    const auto integer = [&](const mir::Operand& arg) {
      return types_.is_integer(arg.type) || types_.is_enum(arg.type);
    };
    const bool fill = call.mem == mir::MemIntrinsic::Fill;
    if (!pointer(call.args[0]) ||
        (fill ? !integer(call.args[1]) : !pointer(call.args[1])) ||
        !integer(call.args[2])) {
      return fail("mem intrinsic: argument types do not match the operation");
    }
    const std::optional<std::uint64_t> length = constant_value(state, call.args[2]);
    const bool non_zero_length = !length.has_value() || *length != 0;
    const auto null_argument = [&](std::size_t index) {
      if (std::holds_alternative<mir::NullConstant>(call.args[index].value)) return true;
      const std::optional<std::uint32_t> local = pointer_local(call.args[index]);
      return local.has_value() && state.null_pointers.contains(*local);
    };
    if (non_zero_length && (null_argument(0) || (!fill && null_argument(1)))) {
      return fail_user(span, "mem intrinsic: null pointer with a nonzero or unknown length");
    }

    const auto origin = [&](std::size_t index) -> std::optional<PointerOrigin> {
      const std::optional<std::uint32_t> local = pointer_local(call.args[index]);
      if (!local.has_value()) return std::nullopt;
      const auto found = state.origins.find(*local);
      if (found == state.origins.end()) return std::nullopt;
      return found->second;
    };
    const auto check_capacity = [&](std::size_t index, const char* what) {
      if (!length.has_value()) return true;
      const std::optional<PointerOrigin> known = origin(index);
      if (!known.has_value() || !known->capacity_known) return true;
      if (*length > known->capacity) {
        return fail_user(span, std::string("mem intrinsic: ") + what +
                                " length exceeds the object's size");
      }
      return true;
    };
    if (!check_capacity(0, "destination")) return false;
    if (!fill && !check_capacity(1, "source")) return false;

    if (call.mem == mir::MemIntrinsic::Copy && length.has_value() && *length > 0) {
      const std::optional<std::uint32_t> destination_local = pointer_local(call.args[0]);
      const std::optional<std::uint32_t> source_local = pointer_local(call.args[1]);
      if (destination_local.has_value() && source_local.has_value() &&
          *destination_local == *source_local) {
        return fail_user(span,
                          "mem intrinsic: memcpy source and destination are the same address");
      }
      const std::optional<PointerOrigin> destination = origin(0);
      const std::optional<PointerOrigin> source = origin(1);
      if (destination.has_value() && source.has_value() &&
          destination->offset_known && source->offset_known &&
          destination->root == source->root) {
        const std::uint64_t destination_begin = destination->offset;
        const std::uint64_t destination_end = destination_begin + *length;
        const std::uint64_t source_begin = source->offset;
        const std::uint64_t source_end = source_begin + *length;
        if (destination_begin < source_end && source_begin < destination_end) {
          return fail_user(span, "mem intrinsic: memcpy source and destination overlap");
        }
      }
    }
    return true;
  }


  bool Verifier::check_ref_alignment(const mir::MirFunction& function, const mir::CallStmt& call,
                           bool unsafe, const Verifier::CheckState& state) {
    if (unsafe || call.args.empty()) return true;
    if (!call.callee.valid() || call.callee.value() >= unit_.functions.size()) return true;
    const mir::MirFunction& callee = unit_.functions[call.callee.value()];
    const std::size_t count = std::min(call.args.size(), callee.params.size());
    for (std::size_t i = 0; i < count; ++i) {
      const MirLocalId param = callee.params[i];
      if (!param.valid() || param.value() >= callee.locals.size()) continue;
      if (!callee.locals[param.value()].is_ref) continue;
      const std::optional<std::uint32_t> local = pointer_local(call.args[i]);
      if (!local.has_value()) continue;
      const auto found = state.origins.find(*local);
      if (found == state.origins.end()) continue;
      const TypeId parameter_type = callee.locals[param.value()].type;
      if (!types_.valid(parameter_type) || !types_.is_pointer(parameter_type)) continue;
      const TypeId referred = types_.unqualified(types_.info(parameter_type).element);
      if (!types_.valid(referred)) continue;
      const std::uint32_t required = types_.info(referred).align;
      const std::optional<std::uint32_t> actual =
          origin_alignment(function, found->second);
      if (actual.has_value() && *actual < required) {
        return fail("ref argument is not aligned for its type");
      }
    }
    return true;
  }


  Verifier::CheckState Verifier::simulate_out(const mir::MirFunction& function, const mir::Stmt& statement,
                          Verifier::CheckState state) {
    kill_invalidated(statement, state);
    apply_constant_assignment(statement, state);
    apply_pointer_origin(function, statement, state);
    if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
      mark_check_key(state, bounds_key(*check));
    } else if (const auto* check = std::get_if<mir::CheckNullStmt>(&statement.data)) {
      mark_check_key(state, null_key(*check));
    }
    return state;
  }


  bool Verifier::same_flow_state(const Verifier::CheckState& left, const Verifier::CheckState& right) {
    return left.available == right.available && left.constants == right.constants &&
           left.origins == right.origins && left.null_pointers == right.null_pointers;
  }


  Verifier::CheckState Verifier::join_flow_states(const Verifier::CheckState& left, const Verifier::CheckState& right) {
    CheckState joined;
    joined.available = left.available;
    joined.available.intersect_with(right.available);
    {
      // Both runs are sorted by local id: intersect keys that carry the same value.
      std::size_t i = 0;
      std::size_t j = 0;
      while (i < left.constants.size() && j < right.constants.size()) {
        const auto& left_entry = left.constants[i];
        const auto& right_entry = right.constants[j];
        if (left_entry.first < right_entry.first) {
          ++i;
        } else if (right_entry.first < left_entry.first) {
          ++j;
        } else {
          if (left_entry.second == right_entry.second) joined.constants.push_back(left_entry);
          ++i;
          ++j;
        }
      }
    }
    for (const auto& origin : left.origins) {
      const auto found = right.origins.find(origin.first);
      if (found != right.origins.end() && found->second == origin.second) {
        joined.origins.insert(origin);
      }
    }
    std::set_intersection(left.null_pointers.begin(), left.null_pointers.end(),
                          right.null_pointers.begin(), right.null_pointers.end(),
                          std::inserter(joined.null_pointers,
                                        joined.null_pointers.begin()));
    return joined;
  }


  void Verifier::verify_check_order(const mir::MirFunction& function, std::size_t function_index) {
    const std::size_t blocks = function.blocks.size();
    // Dense key ids for this function: every bounds/null check's key gets one, and the
    // kill lists name the ids a write to each local invalidates (its own root records,
    // and the bounds keys that index through it).
    CheckKeyTable table;
    const auto register_key = [&](const CheckKey& key) {
      if (table.ids.find(key) != table.ids.end()) return;
      table.ids.emplace(key, static_cast<std::uint32_t>(table.keys.size()));
      table.keys.push_back(key);
    };
    for (const mir::BasicBlock& block : function.blocks) {
      for (const mir::Stmt& statement : block.stmts) {
        if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
          if (const auto key = bounds_key(*check)) register_key(*key);
        } else if (const auto* check = std::get_if<mir::CheckNullStmt>(&statement.data)) {
          if (const auto key = null_key(*check)) register_key(*key);
        }
      }
    }
    table.kill_lists.resize(function.locals.size());
    for (std::size_t i = 0; i < table.keys.size(); ++i) {
      const CheckKey& key = table.keys[i];
      const auto id = static_cast<std::uint32_t>(i);
      if (key.root < table.kill_lists.size()) table.kill_lists[key.root].push_back(id);
      if (key.kind == CheckKey::Kind::Bounds && key.index < table.kill_lists.size() &&
          key.index != key.root) {
        table.kill_lists[key.index].push_back(id);
      }
    }
    // A kill list larger than a few words pays for a mask: the kill becomes one word-wise
    // and-not instead of one reset per key (an array root can own thousands of bounds keys
    // and every element store kills all of them).
    for (std::size_t local = 0; local < table.kill_lists.size(); ++local) {
      const auto& list = table.kill_lists[local];
      if (list.size() < 64) continue;
      CheckKeyBits mask(table.keys.size());
      for (const std::uint32_t id : list) mask.set(id);
      table.kill_masks.emplace(static_cast<std::uint32_t>(local), std::move(mask));
    }
    const CheckKeyTable* saved_keys = check_keys_;
    check_keys_ = &table;
    // Restores the previous table on every return path below.
    struct RestoreCheckKeys {
      const CheckKeyTable*& slot;
      const CheckKeyTable* saved;
      ~RestoreCheckKeys() { slot = saved; }
    } restore_check_keys{check_keys_, saved_keys};

    // Dataflow states only need the facts a later block can consult: verify_block_check_order
    // re-derives in-block facts from the statements again. A local is relevant when it is
    // used in a block other than the ones that assign it, plus the copy chains feeding a
    // relevant local. Facts for every other local are dropped from the per-block and
    // per-edge dataflow states, so a function with thousands of indexed accesses does not
    // store a full constant/origin table at every block and every fail edge.
    std::vector<bool> state_relevant(function.locals.size(), false);
    {
      const std::size_t locals = function.locals.size();
      std::vector<std::vector<std::size_t>> used_blocks(locals);
      std::vector<std::vector<std::size_t>> assigned_blocks(locals);
      std::vector<std::pair<std::uint32_t, std::uint32_t>> copy_edges;  // to <- from
      for (std::size_t b = 0; b < blocks; ++b) {
        const mir::BasicBlock& block = function.blocks[b];
        const auto note_place = [&](const mir::Place& place) {
          if (place.local.valid() && place.local.value() < locals) {
            used_blocks[place.local.value()].push_back(b);
          }
          for (const mir::Projection& projection : place.projections) {
            if (projection.index.valid() && projection.index.value() < locals) {
              used_blocks[projection.index.value()].push_back(b);
            }
          }
        };
        for (const mir::Stmt& statement : block.stmts) {
          for_each_stmt_place(statement, note_place);
          const auto* assign = std::get_if<mir::AssignStmt>(&statement.data);
          if (assign == nullptr || !assign->place.projections.empty() ||
              !assign->place.local.valid() || assign->place.local.value() >= locals) {
            continue;
          }
          const auto target = static_cast<std::uint32_t>(assign->place.local.value());
          assigned_blocks[target].push_back(b);
          const mir::Operand* source = nullptr;
          if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
            source = operand;
          } else if (const auto* cast = std::get_if<mir::CastRvalue>(&assign->rvalue)) {
            source = &cast->operand;
          }
          if (source == nullptr) continue;
          if (const auto* place = std::get_if<mir::Place>(&source->value);
              place != nullptr && place->projections.empty() && place->local.valid() &&
              place->local.value() < locals) {
            copy_edges.push_back({target, static_cast<std::uint32_t>(place->local.value())});
          }
        }
        if (block.terminator.has_value()) {
          std::visit(
              [&](const auto& terminator) {
                using T = std::decay_t<decltype(terminator)>;
                if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
                  if (const auto* place =
                          std::get_if<mir::Place>(&terminator.condition.value)) {
                    note_place(*place);
                  }
                } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
                  if (terminator.has_value) {
                    if (const auto* place =
                            std::get_if<mir::Place>(&terminator.value.value)) {
                      note_place(*place);
                    }
                  }
                }
              },
              *block.terminator);
        }
      }
      for (std::size_t local = 0; local < locals; ++local) {
        for (const std::size_t b : used_blocks[local]) {
          if (std::find(assigned_blocks[local].begin(), assigned_blocks[local].end(), b) ==
              assigned_blocks[local].end()) {
            state_relevant[local] = true;
            break;
          }
        }
      }
      for (bool changed = true; changed;) {
        changed = false;
        for (const auto& [to, from] : copy_edges) {
          if (state_relevant[to] && !state_relevant[from]) {
            state_relevant[from] = true;
            changed = true;
          }
        }
      }
    }
    const auto prune_state = [&](CheckState& state) {
      const auto relevant = [&](std::uint32_t local) {
        return local < state_relevant.size() && state_relevant[local];
      };
      auto& constants = state.constants;
      constants.erase(
          std::remove_if(constants.begin(), constants.end(),
                         [&](const std::pair<std::uint32_t, std::uint64_t>& entry) {
                           return !relevant(entry.first);
                         }),
          constants.end());
      for (auto it = state.origins.begin(); it != state.origins.end();) {
        if (relevant(it->first)) {
          ++it;
        } else {
          it = state.origins.erase(it);
        }
      }
      for (auto it = state.null_pointers.begin(); it != state.null_pointers.end();) {
        if (relevant(*it)) {
          ++it;
        } else {
          it = state.null_pointers.erase(it);
        }
      }
    };

    std::vector<std::vector<std::pair<std::size_t, std::optional<std::size_t>>>> predecessors(
        blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      const mir::BasicBlock& block = function.blocks[b];
      for (std::size_t i = 0; i < block.stmts.size(); ++i) {
        for_each_fail_block(block.stmts[i], [&](BlockId fail) {
          if (fail.valid() && fail.value() < blocks) {
            predecessors[fail.value()].push_back({b, i});
          }
        });
      }
      if (!block.terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              if (terminator.target.valid() && terminator.target.value() < blocks) {
                predecessors[terminator.target.value()].push_back({b, std::nullopt});
              }
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              for (BlockId target : {terminator.then_block, terminator.else_block}) {
                if (target.valid() && target.value() < blocks) {
                  predecessors[target.value()].push_back({b, std::nullopt});
                }
              }
            }
          },
          *block.terminator);
    }

    // Every state slot holds TOP (the universal state: every key available, no facts) as
    // an empty optional, and the state is only materialized when it differs from TOP.
    // A function with thousands of checks therefore does not keep a copy of the whole
    // key universe at every block and every fail edge. Reading an empty slot yields
    // `top_state`, exactly like the eager initialization did.
    CheckState top_state;
    top_state.available = CheckKeyBits::all(table.keys.size());
    std::vector<std::optional<CheckState>> in_sets(blocks);
    std::vector<std::optional<CheckState>> out_sets(blocks);
    std::map<EdgeKey, std::optional<CheckState>> edge_states;
    const auto slot_is = [&](const std::optional<CheckState>& slot,
                             const CheckState& state) {
      return same_flow_state(slot.has_value() ? *slot : top_state, state);
    };
    const auto store_slot = [&](std::optional<CheckState>& slot, const CheckState& state) {
      if (same_flow_state(top_state, state)) {
        slot.reset();
      } else {
        slot = state;
      }
    };
    // Worklist propagation from the universal state downward: a block is revisited only
    // after a predecessor edge's state shrinks, so large functions converge quickly.
    std::vector<std::vector<std::size_t>> normal_successors(blocks);
    std::vector<std::map<EdgeKey, std::vector<std::size_t>>> edge_successors(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      for (const auto& pred : predecessors[b]) {
        if (pred.second.has_value()) {
          edge_successors[pred.first][{pred.first, *pred.second}].push_back(b);
        } else {
          normal_successors[pred.first].push_back(b);
        }
      }
    }
    std::vector<std::size_t> worklist;
    std::vector<bool> queued(blocks, false);
    const auto enqueue = [&](std::size_t b) {
      if (!queued[b]) {
        queued[b] = true;
        worklist.push_back(b);
      }
    };
    if (function.entry.valid() && function.entry.value() < blocks) {
      in_sets[function.entry.value()] = CheckState{};
    }
    // Seed every block: landing-pad/cleanup blocks have no graph predecessor here but
    // their out-state (constants, availability) still flows into their successors.
    for (std::size_t b = 0; b < blocks; ++b) enqueue(b);
    std::vector<bool> processed(blocks, false);
    std::size_t head = 0;
    std::size_t iterations = 0;
    while (head < worklist.size()) {
      const std::size_t b = worklist[head++];
      queued[b] = false;
      const std::uint64_t check_budget =
          static_cast<std::uint64_t>(blocks) *
              (static_cast<std::uint64_t>(function.locals.size()) +
               static_cast<std::uint64_t>(table.keys.size()) + 2) *
              8 +
          4096;
      if (++iterations > check_budget) {
        fail("function " + std::to_string(function_index) +
             ": check availability analysis did not converge");
        return;
      }
      CheckState next = top_state;
      if (function.entry.valid() && function.entry.value() == b) {
        next = CheckState{};
      } else {
        bool first = true;
        for (const auto& predecessor : predecessors[b]) {
          const std::optional<CheckState>& source =
              predecessor.second.has_value()
                  ? edge_states[{predecessor.first, *predecessor.second}]
                  : out_sets[predecessor.first];
          const CheckState& source_state = source.has_value() ? *source : top_state;
          if (first) {
            next = source_state;
            first = false;
          } else {
            next = join_flow_states(next, source_state);
          }
        }
      }
      const bool in_changed = !slot_is(in_sets[b], next);
      store_slot(in_sets[b], next);
      if (!in_changed && processed[b]) continue;
      processed[b] = true;
      CheckState state = std::move(next);
      const mir::BasicBlock& block = function.blocks[b];
      for (std::size_t i = 0; i < block.stmts.size(); ++i) {
        for_each_fail_block(block.stmts[i], [&](BlockId) {
          if (slot_is(edge_states[{b, i}], state)) return;
          store_slot(edge_states[{b, i}], state);
          for (std::size_t target : edge_successors[b][{b, i}]) {
            enqueue(target);
          }
        });
        state = simulate_out(function, block.stmts[i], std::move(state));
        prune_state(state);
      }
      if (!slot_is(out_sets[b], state)) {
        store_slot(out_sets[b], state);
        for (std::size_t succ : normal_successors[b]) {
          enqueue(succ);
        }
      }
    }

    for (std::size_t b = 0; b < blocks; ++b) {
      verify_block_check_order(function, function_index, b,
                               in_sets[b].has_value() ? *in_sets[b] : top_state);
      if (!error_.empty()) return;
    }
  }


  void Verifier::verify_block_check_order(const mir::MirFunction& function, std::size_t function_index,
                                std::size_t block_index, const Verifier::CheckState& in_state) {
    CheckState state = in_state;
    state.dynamic_lengths.clear();
    const mir::BasicBlock& block = function.blocks[block_index];
    for (const mir::Stmt& statement : block.stmts) {
      for_each_stmt_place(statement, [&](const mir::Place& place) {
        if (error_.empty()) {
          require_place_checks(function, place, statement.unsafe, state);
        }
      });
      if (!error_.empty()) {
        if (!failure_user_reported_) {
          error_ = "function " + std::to_string(function_index) + ", block " +
                   std::to_string(block_index) + ": " + error_;
        }
        return;
      }

      kill_invalidated(statement, state);
      apply_constant_assignment(statement, state);
      apply_pointer_origin(function, statement, state);

      if (const auto* call = std::get_if<mir::CallStmt>(&statement.data)) {
        if (!check_mem_intrinsic(*call, statement.span, state)) return;
        if (!check_ref_alignment(function, *call, statement.unsafe, state)) return;
      }

      if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
        if (!statement.unsafe &&
            !require_place_checks(function, check->array, statement.unsafe, state)) {
          return;
        }
        const std::optional<TypeId> array_type = lenient_place_type(function, check->array);
        if (!array_type.has_value()) continue;
        if (!check->has_dynamic_length) {
          if (types_.kind(*array_type) != TypeKind::Array) {
            fail("bounds check: static length on a non-static array");
            continue;
          }
          if (check->length != types_.info(*array_type).length) {
            fail("bounds check: length does not match the guarded array");
            continue;
          }
        } else if (types_.is_elements(types_.unqualified(*array_type))) {
          // Elements<T> indexing reads its own `$len` field into a local before the check;
          // the MIR lowering guarantees the length operand matches the view width.
        } else {
          if (types_.kind(*array_type) != TypeKind::DynamicArray) {
            fail("bounds check: dynamic length on a non-dynamic array");
            continue;
          }
          const std::optional<MirLocalId> length_local =
              simple_place_local(check->length_operand);
          if (!length_local.has_value()) {
            fail("bounds check: dynamic length is not a local");
            continue;
          }
          const auto found = state.dynamic_lengths.find(length_local->value());
          if (found == state.dynamic_lengths.end() ||
              found->second.first != check->array.local.value() ||
              found->second.second != place_path(check->array)) {
            fail("bounds check: dynamic length is not the guarded array's own length");
            continue;
          }
        }
        mark_check_key(state, bounds_key(*check));
      } else if (const auto* check = std::get_if<mir::CheckNullStmt>(&statement.data)) {
        mark_check_key(state, null_key(*check));
      } else if (const auto* length = std::get_if<mir::DynamicLengthStmt>(&statement.data)) {
        if (length->destination.valid()) {
          if (const auto* place = std::get_if<mir::Place>(&length->value.value)) {
            state.dynamic_lengths[length->destination.value()] = {
                place->local.value(), place_path(*place)};
          } else {
            state.dynamic_lengths.erase(length->destination.value());
          }
        }
      }
    }
    if (!error_.empty()) {
      if (!failure_user_reported_) {
        error_ = "function " + std::to_string(function_index) + ", block " +
                 std::to_string(block_index) + ": " + error_;
      }
      return;
    }

    if (block.terminator.has_value()) {
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            bool unsafe = false;
            if constexpr (std::is_same_v<T, mir::BranchTerminator> ||
                          std::is_same_v<T, mir::ReturnTerminator>) {
              unsafe = terminator.unsafe;
            }
            const auto check_operand = [&](const mir::Operand& operand) {
              if (const auto* place = std::get_if<mir::Place>(&operand.value)) {
                require_place_checks(function, *place, unsafe, state);
              }
            };
            if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              check_operand(terminator.condition);
            } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
              if (terminator.has_value) check_operand(terminator.value);
            }
          },
          *block.terminator);
      if (!error_.empty() && !failure_user_reported_) {
        error_ = "function " + std::to_string(function_index) + ", block " +
                 std::to_string(block_index) + ": " + error_;
      }
    }
  }


  bool Verifier::check_policy(mir::CheckPolicy policy, bool unsafe, const char* where) {
    switch (policy) {
      case mir::CheckPolicy::AlwaysCheck:
      case mir::CheckPolicy::DebugOnly:
      case mir::CheckPolicy::ReleaseElidable:
        return true;
      case mir::CheckPolicy::UnsafeNoCheck:
        if (!unsafe) {
          return fail(std::string(where) +
                      ": UnsafeNoCheck outside an unsafe statement");
        }
        return true;
    }
    return fail(std::string(where) + ": invalid check policy");
  }


  bool Verifier::check_fail_block(const mir::MirFunction& function, BlockId fail_block, TypeId expected,
                        const char* where) {
    if (!fail_block.valid() || fail_block.value() >= function.blocks.size()) {
      return fail(std::string(where) + ": fail block out of range");
    }
    const mir::BasicBlock& block = function.blocks[fail_block.value()];
    if (block.stmts.empty()) {
      return fail(std::string(where) + ": fail block does not raise the expected error");
    }
    const auto* raised = std::get_if<mir::RaiseExceptionStmt>(&block.stmts.front().data);
    if (raised == nullptr || raised->tag != expected) {
      return fail(std::string(where) + ": fail block does not raise the expected error");
    }
    return true;
  }

}  // namespace mir_verify_detail
}  // namespace muc





