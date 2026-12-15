// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for the Phase 0 task runtime skeleton
// not:       compiler `para` lowering or M:N scheduler (Phase 1)
// pass:      tests
// concept:   task runtime

#include <cstdint>
#include <vector>

#include "muc_task.h"
#include "test_framework.hpp"

namespace {

struct YieldOrder {
  std::vector<char> events;
};

struct SpawnProbe {
  uint64_t main_id = 0;
  uint64_t seen_id = 0;
  MucTask* seen_current = nullptr;
  int ran = 0;
};

struct NestedProbe {
  int child_ran = 0;
  int parent_after_child = 0;
  MucTaskStatus child_spawn = MUC_TASK_ERR_BUSY;
  MucTaskStatus child_join = MUC_TASK_ERR_BUSY;
};

struct ExceptionProbe {
  const void* descriptor = nullptr;
  void* payload = nullptr;
};

struct StackProbe {
  int bounds_ok = 0;
  int marker_inside = 0;
  uintptr_t low = 0;
  uintptr_t high = 0;
  size_t remaining = 0;
};

void spawn_probe_entry(void* argument) {
  auto* probe = static_cast<SpawnProbe*>(argument);
  probe->seen_id = muc_task_current_id();
  probe->seen_current = muc_task_current();
  probe->ran = 1;
}

void order_a_entry(void* argument) {
  auto* order = static_cast<YieldOrder*>(argument);
  order->events.push_back('a');
  muc_task_yield();
  order->events.push_back('b');
}

void order_b_entry(void* argument) {
  auto* order = static_cast<YieldOrder*>(argument);
  order->events.push_back('c');
  muc_task_yield();
  order->events.push_back('d');
}

void nested_child_entry(void* argument) {
  auto* probe = static_cast<NestedProbe*>(argument);
  probe->child_ran += 1;
}

void nested_parent_entry(void* argument) {
  auto* probe = static_cast<NestedProbe*>(argument);
  MucTask* child = nullptr;
  probe->child_spawn =
      muc_task_spawn(nested_child_entry, probe, 0, &child);
  if (probe->child_spawn == MUC_TASK_OK) {
    probe->child_join = muc_task_join(child, nullptr);
  }
  probe->parent_after_child = probe->child_ran;
}

void exception_entry(void* argument) {
  auto* probe = static_cast<ExceptionProbe*>(argument);
  if (probe->descriptor != nullptr) {
    muc_task_set_exception(probe->descriptor, probe->payload);
  }
}

void stack_probe_entry(void* argument) {
  auto* probe = static_cast<StackProbe*>(argument);
  void* low = nullptr;
  void* high = nullptr;
  probe->bounds_ok = muc_task_current_stack_bounds(&low, &high);
  probe->low = static_cast<uintptr_t>(reinterpret_cast<std::uintptr_t>(low));
  probe->high = static_cast<uintptr_t>(reinterpret_cast<std::uintptr_t>(high));
  volatile char marker = 0;
  const uintptr_t address = reinterpret_cast<uintptr_t>(&marker);
  probe->marker_inside = probe->low < address && address < probe->high;
  probe->remaining = muc_task_current_stack_remaining();
  muc_task_stack_check();
}

}  // namespace

MU_TEST(task, single_carrier_spawn_and_join) {
  CHECK_EQ(muc_task_runtime_init(), MUC_TASK_OK);
  CHECK_EQ(muc_task_current(), nullptr);
  CHECK_EQ(muc_task_current_id(), 1u);

  SpawnProbe probe;
  probe.main_id = muc_task_current_id();
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(spawn_probe_entry, &probe, 0, &task), MUC_TASK_OK);
  CHECK(task != nullptr);
  MucTaskException exception{};
  CHECK_EQ(muc_task_join(task, &exception), MUC_TASK_OK);
  CHECK_EQ(exception.type_descriptor, nullptr);
  CHECK_EQ(exception.payload, nullptr);
  CHECK_EQ(probe.ran, 1);
  CHECK(probe.seen_current != nullptr);
  CHECK(probe.seen_id != 0u);
  CHECK(probe.seen_id != probe.main_id);
  CHECK_EQ(muc_task_current(), nullptr);
  CHECK_EQ(muc_task_current_id(), 1u);
  muc_task_runtime_shutdown();
}

MU_TEST(task, yield_round_robin_order) {
  CHECK_EQ(muc_task_runtime_init(), MUC_TASK_OK);
  YieldOrder order;
  MucTask* a = nullptr;
  MucTask* b = nullptr;
  CHECK_EQ(muc_task_spawn(order_a_entry, &order, 0, &a), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(order_b_entry, &order, 0, &b), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(b, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(a, nullptr), MUC_TASK_OK);
  const std::vector<char> expected{'a', 'c', 'b', 'd'};
  CHECK(order.events == expected);
  muc_task_runtime_shutdown();
}

MU_TEST(task, nested_task_blocks_parent_until_join) {
  CHECK_EQ(muc_task_runtime_init(), MUC_TASK_OK);
  NestedProbe probe;
  MucTask* parent = nullptr;
  CHECK_EQ(muc_task_spawn(nested_parent_entry, &probe, 0, &parent), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(parent, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.child_spawn, MUC_TASK_OK);
  CHECK_EQ(probe.child_join, MUC_TASK_OK);
  CHECK_EQ(probe.child_ran, 1);
  CHECK_EQ(probe.parent_after_child, 1);
  muc_task_runtime_shutdown();
}

MU_TEST(task, boundary_exception_one_time_transfer) {
  CHECK_EQ(muc_task_runtime_init(), MUC_TASK_OK);
  int descriptor_tag = 0;
  int payload_storage = 0;
  ExceptionProbe probe;
  probe.descriptor = &descriptor_tag;
  probe.payload = &payload_storage;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(exception_entry, &probe, 0, &task), MUC_TASK_OK);
  MucTaskException exception{};
  exception.type_descriptor = &descriptor_tag;
  exception.payload = &payload_storage;
  CHECK_EQ(muc_task_join(task, &exception), MUC_TASK_OK);
  CHECK_EQ(exception.type_descriptor, static_cast<const void*>(&descriptor_tag));
  CHECK_EQ(exception.payload, static_cast<void*>(&payload_storage));

  ExceptionProbe clean;
  MucTask* clean_task = nullptr;
  CHECK_EQ(muc_task_spawn(exception_entry, &clean, 0, &clean_task), MUC_TASK_OK);
  exception.type_descriptor = &descriptor_tag;
  exception.payload = &payload_storage;
  CHECK_EQ(muc_task_join(clean_task, &exception), MUC_TASK_OK);
  CHECK_EQ(exception.type_descriptor, nullptr);
  CHECK_EQ(exception.payload, nullptr);
  muc_task_runtime_shutdown();
}

MU_TEST(task, stack_size_validation_and_bounds) {
  CHECK_EQ(muc_task_runtime_init(), MUC_TASK_OK);
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(stack_probe_entry, nullptr, 1, &task),
           MUC_TASK_ERR_STACK_SIZE);
  CHECK_EQ(task, nullptr);
  CHECK_EQ(muc_task_spawn(stack_probe_entry, nullptr,
                          MUC_TASK_MAX_STACK_BYTES + 1, &task),
           MUC_TASK_ERR_STACK_SIZE);
  CHECK_EQ(task, nullptr);
  CHECK_EQ(muc_task_spawn(nullptr, nullptr, 0, &task),
           MUC_TASK_ERR_INVALID_ARGUMENT);
  CHECK_EQ(task, nullptr);

  StackProbe probe;
  CHECK_EQ(muc_task_spawn(stack_probe_entry, &probe, 64 * 1024, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.bounds_ok, 1);
  CHECK_EQ(probe.marker_inside, 1);
  CHECK(probe.high > probe.low);
  CHECK(probe.high - probe.low >= 64u * 1024u);
  CHECK_EQ(probe.high % MUC_TASK_STACK_ALIGNMENT, 0u);
  CHECK(probe.remaining > 0u);
  CHECK(probe.remaining <= probe.high - probe.low);

  void* low = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
  void* high = reinterpret_cast<void*>(static_cast<uintptr_t>(0x2));
  CHECK_EQ(muc_task_current_stack_bounds(&low, &high), 0);
  CHECK_EQ(low, nullptr);
  CHECK_EQ(high, nullptr);
  CHECK_EQ(muc_task_current_stack_remaining(), 0u);
  muc_task_stack_check();
  muc_task_runtime_shutdown();
}

MU_TEST(task, spawned_ids_are_unique_and_monotonic) {
  CHECK_EQ(muc_task_runtime_init(), MUC_TASK_OK);
  SpawnProbe first;
  SpawnProbe second;
  MucTask* first_task = nullptr;
  MucTask* second_task = nullptr;
  CHECK_EQ(muc_task_spawn(spawn_probe_entry, &first, 0, &first_task), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(spawn_probe_entry, &second, 0, &second_task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(first_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(second_task, nullptr), MUC_TASK_OK);
  CHECK(first.seen_id >= 2u);
  CHECK(second.seen_id > first.seen_id);
  CHECK_EQ(muc_task_current_id(), 1u);
  muc_task_runtime_shutdown();
}
