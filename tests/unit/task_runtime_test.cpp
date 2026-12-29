// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for the Phase 1 M:N task runtime and sync primitives
// not:       compiler `para` lowering or standard library wrappers (Phase 1+)
// pass:      tests
// concept:   task runtime

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "muc_task.h"
#include "muc_task_sync.h"
#include "muc_gate.h"
#include "muc_task.h"
#include "test_framework.hpp"

namespace {

MucTaskStatus init_single(void) {
  const MucTaskConfig config{1, 0};
  return muc_task_runtime_init_config(&config);
}

MucTaskStatus init_multi(size_t carriers) {
  const MucTaskConfig config{carriers, 0};
  return muc_task_runtime_init_config(&config);
}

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

struct ParallelProbe {
  std::atomic<int>* flag = nullptr;
  int saw_other = 0;
};

struct SyncState {
  MucTaskMutex mutex;
  MucTaskCondvar condvar;
  MucTaskSemaphore semaphore;
  MucTaskBarrier barrier;
  MucTaskOnce once;
  MucTaskRwLock rwlock;
  int ready = 0;
  int consumed = 0;
  int once_count = 0;
  int shared_value = 0;
  int read_value = 0;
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
  probe->child_spawn = muc_task_spawn(nested_child_entry, probe, 0, &child);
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
  probe->low = reinterpret_cast<std::uintptr_t>(low);
  probe->high = reinterpret_cast<std::uintptr_t>(high);
  volatile char marker = 0;
  const uintptr_t address = reinterpret_cast<uintptr_t>(&marker);
  probe->marker_inside = probe->low < address && address < probe->high;
  probe->remaining = muc_task_current_stack_remaining();
  muc_task_stack_check();
}

void parallel_spin_entry(void* argument) {
  auto* probe = static_cast<ParallelProbe*>(argument);
  probe->flag->store(1);
  for (int i = 0; i < 200000000; ++i) {
    if (probe->flag->load() == 2) {
      probe->saw_other = 1;
      return;
    }
  }
}

void parallel_signal_entry(void* argument) {
  auto* probe = static_cast<ParallelProbe*>(argument);
  probe->flag->store(2);
}

void once_body(void* argument) {
  auto* state = static_cast<SyncState*>(argument);
  state->once_count += 1;
}

void sync_producer_entry(void* argument) {
  auto* state = static_cast<SyncState*>(argument);
  muc_task_barrier_wait(&state->barrier);
  muc_task_once_call(&state->once, once_body, state);
  muc_task_rwlock_write_lock(&state->rwlock);
  state->shared_value = 42;
  muc_task_rwlock_write_unlock(&state->rwlock);
  muc_task_mutex_lock(&state->mutex);
  state->ready = 1;
  muc_task_condvar_signal(&state->condvar);
  muc_task_mutex_unlock(&state->mutex);
  muc_task_semaphore_release(&state->semaphore);
}

void sync_consumer_entry(void* argument) {
  auto* state = static_cast<SyncState*>(argument);
  muc_task_barrier_wait(&state->barrier);
  muc_task_once_call(&state->once, once_body, state);
  muc_task_mutex_lock(&state->mutex);
  while (state->ready == 0) {
    muc_task_condvar_wait(&state->condvar, &state->mutex);
  }
  state->consumed = state->ready;
  muc_task_mutex_unlock(&state->mutex);
  muc_task_semaphore_acquire(&state->semaphore);
  muc_task_rwlock_read_lock(&state->rwlock);
  state->read_value = state->shared_value;
  muc_task_rwlock_read_unlock(&state->rwlock);
}

}  // namespace

MU_TEST(task, single_carrier_spawn_and_join) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  // The main thread runs inside the root task (id 1) on its OS stack.
  MucTask* root = muc_task_current();
  CHECK(root != nullptr);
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
  CHECK_EQ(muc_task_current(), root);
  CHECK_EQ(muc_task_current_id(), 1u);
  muc_task_runtime_shutdown();
}

MU_TEST(task, yield_round_robin_order) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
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
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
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
  CHECK_EQ(init_single(), MUC_TASK_OK);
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

namespace {

int join_discard_drop_calls = 0;
int join_discard_tag = 0;
int join_discard_payload = 0;

void join_discard_drop(void* payload) {
  (void)payload;
  join_discard_drop_calls += 1;
}

void join_discard_entry(void* argument) {
  (void)argument;
  muc_task_set_exception_drop(&join_discard_tag, &join_discard_payload,
                              join_discard_drop);
}

}  // namespace

MU_TEST(task, join_discard_releases_boundary_exception) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  join_discard_drop_calls = 0;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(join_discard_entry, nullptr, 0, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(join_discard_drop_calls, 1);
  muc_task_runtime_shutdown();
}

MU_TEST(task, stack_size_validation_and_bounds) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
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

  // The root task reports the main OS stack bounds.
  void* low = nullptr;
  void* high = nullptr;
  CHECK_EQ(muc_task_current_stack_bounds(&low, &high), 1);
  CHECK(low != nullptr);
  CHECK(high != nullptr);
  CHECK(reinterpret_cast<uintptr_t>(high) > reinterpret_cast<uintptr_t>(low));
  const size_t remaining = muc_task_current_stack_remaining();
  CHECK(remaining > 0u);
  CHECK(remaining <=
        reinterpret_cast<uintptr_t>(high) - reinterpret_cast<uintptr_t>(low));
  muc_task_stack_check();
  muc_task_runtime_shutdown();
}

MU_TEST(task, spawned_ids_are_unique_and_monotonic) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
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

MU_TEST(task, multiple_carriers_run_in_parallel) {
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
  std::atomic<int> flag{0};
  ParallelProbe spinner;
  spinner.flag = &flag;
  ParallelProbe signaler;
  signaler.flag = &flag;
  MucTask* spin_task = nullptr;
  MucTask* signal_task = nullptr;
  CHECK_EQ(muc_task_spawn(parallel_spin_entry, &spinner, 0, &spin_task), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(parallel_signal_entry, &signaler, 0, &signal_task),
           MUC_TASK_OK);
  CHECK_EQ(muc_task_join(spin_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(signal_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(spinner.saw_other, 1);
  muc_task_runtime_shutdown();
}

MU_TEST(task, sync_primitives_park_and_wake_on_multiple_carriers) {
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
  SyncState state{};
  muc_task_mutex_init(&state.mutex);
  muc_task_condvar_init(&state.condvar);
  muc_task_semaphore_init(&state.semaphore, 0);
  muc_task_barrier_init(&state.barrier, 2);
  muc_task_once_init(&state.once);
  muc_task_rwlock_init(&state.rwlock);

  MucTask* producer = nullptr;
  MucTask* consumer = nullptr;
  CHECK_EQ(muc_task_spawn(sync_producer_entry, &state, 0, &producer), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(sync_consumer_entry, &state, 0, &consumer), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(producer, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(consumer, nullptr), MUC_TASK_OK);
  CHECK_EQ(state.consumed, 1);
  CHECK_EQ(state.once_count, 1);
  CHECK_EQ(state.shared_value, 42);
  CHECK_EQ(state.read_value, 42);
  CHECK_EQ(state.semaphore.count, 0);
  CHECK_EQ(state.mutex.locked, 0u);
  CHECK_EQ(state.rwlock.readers, 0u);
  CHECK_EQ(state.rwlock.writer_active, 0u);
  muc_task_runtime_shutdown();
}

namespace {

struct GateState {
  int a_holds = 0;
  int b_started = 0;
  int b_entered = 0;
  int errors = 0;
  uint64_t main_id = 0;
  uint64_t a_task_id = 0;
};

struct GateProbe {
  void* slot = nullptr;
  GateState* state = nullptr;
};

void gate_a_entry(void* argument) {
  auto* probe = static_cast<GateProbe*>(argument);
  GateState* state = probe->state;
  state->a_task_id = muc_rt_task_current_id();
  void* gate = muc_rt_gate_acquire(&probe->slot);
  if (gate == nullptr) state->errors += 1;
  void* nested = muc_rt_gate_acquire(&probe->slot);
  if (nested != gate) state->errors += 1;
  muc_rt_gate_release(nested);
  state->a_holds = 1;
  muc_task_yield();
  while (state->b_started == 0) muc_task_yield();
  if (state->b_entered != 0) state->errors += 1;
  state->a_holds = 0;
  muc_rt_gate_release(gate);
}

void gate_b_entry(void* argument) {
  auto* probe = static_cast<GateProbe*>(argument);
  GateState* state = probe->state;
  state->b_started = 1;
  void* gate = muc_rt_gate_acquire(&probe->slot);
  if (state->a_holds != 0) state->errors += 1;
  state->b_entered = 1;
  muc_rt_gate_release(gate);
}

}  // namespace

MU_TEST(task, gate_uses_task_identity_and_parks_tasks) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  GateState state{};
  state.main_id = muc_rt_task_current_id();
  GateProbe probe;
  probe.state = &state;
  MucTask* a_task = nullptr;
  MucTask* b_task = nullptr;
  CHECK_EQ(muc_task_spawn(gate_a_entry, &probe, 0, &a_task), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(gate_b_entry, &probe, 0, &b_task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(a_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(b_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(state.main_id, 1u);
  CHECK(state.a_task_id >= 2u);
  CHECK_EQ(state.b_started, 1);
  CHECK_EQ(state.b_entered, 1);
  CHECK_EQ(state.errors, 0);
  CHECK(probe.slot != nullptr);
  muc_rt_gate_destroy(probe.slot);
  muc_task_runtime_shutdown();
}

namespace {

void release_counter_entry(void* argument) { (void)argument; }

void release_counter_hook(void* argument) {
  static_cast<std::atomic<int>*>(argument)->fetch_add(1);
}

}  // namespace

MU_TEST(task, spawn_release_and_task_list) {
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
  std::atomic<int> released{0};
  MucTask* single = nullptr;
  CHECK_EQ(muc_task_spawn_release(release_counter_entry, &released, release_counter_hook,
                                  0, &single),
           MUC_TASK_OK);
  CHECK_EQ(muc_task_join(single, nullptr), MUC_TASK_OK);
  CHECK_EQ(released.load(), 1);

  MucTaskList* list = nullptr;
  CHECK_EQ(muc_task_list_create(&list), MUC_TASK_OK);
  CHECK(list != nullptr);
  for (int i = 0; i < 3; ++i) {
    CHECK_EQ(muc_task_list_spawn(list, release_counter_entry, &released,
                                 release_counter_hook, 0),
             MUC_TASK_OK);
  }
  CHECK_EQ(muc_task_list_join(list, nullptr), MUC_TASK_OK);
  CHECK_EQ(released.load(), 4);
  muc_task_runtime_shutdown();
}

namespace {

struct LocalSlotProbe {
  uint64_t task_id = 0;
  void* marker = nullptr;
  void* initial = nullptr;
  void* after_yield = nullptr;
  int child_initial_null = 0;
  int child_changed_own = 0;
};

void local_child_entry(void* argument) {
  auto* probe = static_cast<LocalSlotProbe*>(argument);
  probe->child_initial_null = muc_task_local_get() == nullptr ? 1 : 0;
  int marker = 0;
  muc_task_local_set(&marker);
  probe->child_changed_own = muc_task_local_get() == &marker ? 1 : 0;
}

void local_task_entry(void* argument) {
  auto* probe = static_cast<LocalSlotProbe*>(argument);
  probe->task_id = muc_task_current_id();
  probe->initial = muc_task_local_get();
  probe->marker = &probe->marker;
  muc_task_local_set(probe->marker);
  muc_task_yield();
  probe->after_yield = muc_task_local_get();
  MucTask* child = nullptr;
  if (muc_task_spawn(local_child_entry, probe, 0, &child) == MUC_TASK_OK) {
    (void)muc_task_join(child, nullptr);
  }
  if (muc_task_local_get() != probe->marker) probe->after_yield = nullptr;
}

struct WaitCountProbe {
  alignas(8) std::uint32_t word = 0;
  std::atomic<int> ready{0};
  std::atomic<int> finished{0};
};

void wait_count_entry(void* argument) {
  auto* probe = static_cast<WaitCountProbe*>(argument);
  probe->ready.fetch_add(1);
  while (__atomic_load_n(&probe->word, __ATOMIC_ACQUIRE) == 0) {
    if (muc_rt_wait32(&probe->word, 0, -1) != MUC_WAIT_OK) return;
  }
  probe->finished.fetch_add(1);
}

struct RootWaitProbe {
  alignas(8) std::uint32_t word = 0;
};

void root_wait_waker_entry(void* argument) {
  auto* probe = static_cast<RootWaitProbe*>(argument);
  __atomic_store_n(&probe->word, 1, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe->word, -1);
}

}  // namespace

MU_TEST(task, root_task_parks_and_resumes_on_wait) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  RootWaitProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(root_wait_waker_entry, &probe, 0, &task), MUC_TASK_OK);
  while (__atomic_load_n(&probe.word, __ATOMIC_ACQUIRE) == 0) {
    CHECK_EQ(muc_rt_wait32(&probe.word, 0, -1), MUC_WAIT_OK);
  }
  CHECK_EQ(probe.word, 1u);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_current_id(), 1u);
  CHECK(muc_task_current() != nullptr);
  muc_task_runtime_shutdown();
}

MU_TEST(task, wait32_validates_arguments_and_rechecks_value) {
  CHECK_EQ(muc_rt_wait32(nullptr, 0, -1), MUC_WAIT_INVALID);
  alignas(8) std::uint32_t word = 0;
  CHECK_EQ(muc_rt_wait32(reinterpret_cast<char*>(&word) + 1, 0, -1),
           MUC_WAIT_INVALID);
  // timeout 0 checks once and reports timeout without parking or initializing.
  CHECK_EQ(muc_rt_wait32(&word, 0, 0), MUC_WAIT_TIMEOUT);
  // Value already differs from expected: return without blocking or initializing.
  word = 7;
  CHECK_EQ(muc_rt_wait32(&word, 0, -1), MUC_WAIT_OK);
  CHECK_EQ(muc_rt_wait32(&word, 7, 0), MUC_WAIT_TIMEOUT);
  CHECK_EQ(muc_rt_wait32(&word, 0, 100), MUC_WAIT_OK);
  CHECK_EQ(muc_rt_wait_many(nullptr, 0, -1, nullptr, nullptr), MUC_WAIT_INVALID);
  MucWaitWord bad_word;
  bad_word.address = reinterpret_cast<char*>(&word) + 1;
  bad_word.expected = 0;
  size_t index = 99;
  CHECK_EQ(muc_rt_wait_many(&bad_word, 1, -1, nullptr, &index), MUC_WAIT_INVALID);
  muc_rt_wake32(&word, 1);  // no waiter: no-op
  muc_rt_wake32(&word, 0);
}

MU_TEST(task, wait32_wakes_task_on_other_carrier) {
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
  alignas(8) std::uint32_t word = 0;
  std::atomic<int> entered{0};
  const auto wait_target = &word;
  auto entry = +[](void* argument) {
    auto* state = static_cast<std::pair<std::uint32_t*, std::atomic<int>*>*>(argument);
    state->second->fetch_add(1);
    while (__atomic_load_n(state->first, __ATOMIC_ACQUIRE) == 0) {
      if (muc_rt_wait32(state->first, 0, -1) != MUC_WAIT_OK) return;
    }
  };
  std::pair<std::uint32_t*, std::atomic<int>*> state{wait_target, &entered};
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(entry, &state, 0, &task), MUC_TASK_OK);
  // Wait until the waiter has run; it may already be parked or about to recheck.
  for (int i = 0; i < 1000000 && entered.load() == 0; ++i) {
    std::this_thread::yield();
  }
  CHECK_EQ(entered.load(), 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  __atomic_store_n(&word, 1, __ATOMIC_RELEASE);
  muc_rt_wake32(&word, -1);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}

MU_TEST(task, wait32_wake_count_wakes_one_waiter_at_a_time) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  WaitCountProbe probe;
  MucTask* first = nullptr;
  MucTask* second = nullptr;
  CHECK_EQ(muc_task_spawn(wait_count_entry, &probe, 0, &first), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(wait_count_entry, &probe, 0, &second), MUC_TASK_OK);
  // Each yield runs one ready task until it parks on the wait.
  for (int i = 0; i < 100 && probe.ready.load() < 2; ++i) muc_task_yield();
  CHECK_EQ(probe.ready.load(), 2);
  muc_task_yield();
  muc_task_yield();
  __atomic_store_n(&probe.word, 1, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.word, 1);
  muc_task_yield();
  CHECK_EQ(probe.finished.load(), 1);
  muc_task_yield();
  CHECK_EQ(probe.finished.load(), 1);
  muc_rt_wake32(&probe.word, 1);
  muc_task_yield();
  CHECK_EQ(probe.finished.load(), 2);
  CHECK_EQ(muc_task_join(first, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(second, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}

MU_TEST(task, wait32_blocks_and_wakes_os_thread) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  alignas(8) std::uint32_t word = 0;
  std::atomic<int> stage{0};
  std::thread waiter([&]() {
    stage.fetch_add(1);
    while (__atomic_load_n(&word, __ATOMIC_ACQUIRE) == 0) {
      if (muc_rt_wait32(&word, 0, -1) != MUC_WAIT_OK) return;
    }
    stage.fetch_add(1);
  });
  while (stage.load() < 1) std::this_thread::yield();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  __atomic_store_n(&word, 1, __ATOMIC_RELEASE);
  muc_rt_wake32(&word, 1);
  waiter.join();
  CHECK_EQ(stage.load(), 2);
  muc_task_runtime_shutdown();
}

MU_TEST(task, local_slot_is_per_task_and_survives_yield) {
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
  int root_value = 0;
  CHECK_EQ(muc_task_local_get(), nullptr);
  muc_task_local_set(&root_value);
  CHECK_EQ(muc_task_local_get(), static_cast<void*>(&root_value));

  LocalSlotProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(local_task_entry, &probe, 0, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK(probe.task_id >= 2u);
  CHECK_EQ(probe.initial, nullptr);
  CHECK_EQ(probe.after_yield, probe.marker);
  CHECK_EQ(probe.child_initial_null, 1);
  CHECK_EQ(probe.child_changed_own, 1);
  // The child's slot write does not affect its parent or the root context.
  CHECK_EQ(muc_task_local_get(), static_cast<void*>(&root_value));
  muc_task_runtime_shutdown();
}

namespace {

// Mirrors MucExcState in runtime/task/muc_task.c (layout shared with codegen).
struct TestExcState {
  void* value;
  uint64_t tag;
  void* message;
  uint64_t message_len;
  uint8_t pending;
};

struct ExcStateProbe {
  std::atomic<uintptr_t> pointers[2]{{0}, {0}};
  std::atomic<int> ready{0};
  std::atomic<int> rounds{0};
  std::atomic<int> failures{0};
};

struct ExcStateTaskArg {
  ExcStateProbe* probe;
  int slot;
};

void exc_state_task_entry(void* argument) {
  auto* arg = static_cast<ExcStateTaskArg*>(argument);
  ExcStateProbe* probe = arg->probe;
  void* initial = muc_task_exc_state();
  if (initial == nullptr) {
    probe->failures.fetch_add(1);
    return;
  }
  TestExcState* state = static_cast<TestExcState*>(initial);
  // A fresh task starts with an all-zero exception state block.
  if (state->value != nullptr || state->tag != 0u || state->message != nullptr ||
      state->message_len != 0u || state->pending != 0u) {
    probe->failures.fetch_add(1);
  }
  void* expected_value = static_cast<void*>(arg);
  void* expected_message = static_cast<void*>(&arg->slot);
  const uint64_t expected_tag = 0x5100u + static_cast<uint64_t>(arg->slot);
  const uint64_t expected_len = 32u + static_cast<uint64_t>(arg->slot);
  state->value = expected_value;
  state->tag = expected_tag;
  state->message = expected_message;
  state->message_len = expected_len;
  state->pending = 1;
  probe->pointers[arg->slot].store(reinterpret_cast<uintptr_t>(state),
                                   std::memory_order_release);
  probe->ready.fetch_add(1, std::memory_order_release);
  for (int i = 0; i < 200000; ++i) {
    muc_task_yield();
    void* current = muc_task_exc_state();
    if (current != static_cast<void*>(state)) {
      probe->failures.fetch_add(1);
      continue;
    }
    TestExcState* s = static_cast<TestExcState*>(current);
    if (s->value != expected_value || s->tag != expected_tag ||
        s->message != expected_message || s->message_len != expected_len ||
        s->pending != 1u) {
      probe->failures.fetch_add(1);
    }
    probe->rounds.fetch_add(1);
    if (probe->ready.load(std::memory_order_acquire) == 2 && i >= 64) break;
  }
}

}  // namespace

MU_TEST(task, exc_state_is_task_local_and_survives_yield) {
  CHECK_EQ(init_multi(2), MUC_TASK_OK);
  TestExcState* root = static_cast<TestExcState*>(muc_task_exc_state());
  CHECK(root != nullptr);
  CHECK_EQ(root->pending, 0u);
  int root_marker = 0;
  root->value = &root_marker;
  root->tag = 77u;
  root->message = &root_marker;
  root->message_len = 3u;
  root->pending = 1;

  ExcStateProbe probe;
  ExcStateTaskArg args[2] = {{&probe, 0}, {&probe, 1}};
  MucTask* tasks[2] = {nullptr, nullptr};
  CHECK_EQ(muc_task_spawn(exc_state_task_entry, &args[0], 0, &tasks[0]), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(exc_state_task_entry, &args[1], 0, &tasks[1]), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(tasks[0], nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(tasks[1], nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.failures.load(), 0);
  CHECK(probe.rounds.load() > 0);
  const uintptr_t p0 = probe.pointers[0].load();
  const uintptr_t p1 = probe.pointers[1].load();
  CHECK(p0 != 0u);
  CHECK(p1 != 0u);
  CHECK(p0 != p1);
  CHECK(p0 != reinterpret_cast<uintptr_t>(root));
  CHECK(p1 != reinterpret_cast<uintptr_t>(root));
  // The tasks' writes never touched the main root task's own state block.
  CHECK_EQ(root->value, static_cast<void*>(&root_marker));
  CHECK_EQ(root->tag, 77u);
  CHECK_EQ(root->message, static_cast<void*>(&root_marker));
  CHECK_EQ(root->message_len, 3u);
  CHECK_EQ(root->pending, 1u);
  CHECK_EQ(muc_task_exc_state(), static_cast<void*>(root));
  muc_task_runtime_shutdown();
}

MU_TEST(task, lock_depth_tracks_current_context) {
  CHECK_EQ(muc_task_current_lock_depth(), 0);
  CHECK_EQ(init_single(), MUC_TASK_OK);
  muc_task_lock_enter();
  muc_task_lock_enter();
  CHECK_EQ(muc_task_current_lock_depth(), 2);
  muc_task_lock_leave();
  CHECK_EQ(muc_task_current_lock_depth(), 1);
  muc_task_lock_leave();
  CHECK_EQ(muc_task_current_lock_depth(), 0);
  muc_task_runtime_shutdown();
}

namespace {

struct ThreadProbe {
  std::atomic<int> ran{0};
  std::atomic<int> release{0};
  MucTask* current = nullptr;
  uint64_t task_id = 0;
  uint64_t os_id = 0;
  int stack_bounds = 0;
  int child_ok = 0;
};

void thread_child_entry(void* argument) {
  *static_cast<int*>(argument) = 5;
}

void thread_probe_entry(void* argument) {
  auto* probe = static_cast<ThreadProbe*>(argument);
  while (probe->release.load() == 0) std::this_thread::yield();
  probe->current = muc_task_current();
  probe->task_id = muc_task_current_id();
  probe->os_id = muc_rt_thread_current_id();
  void* low = nullptr;
  void* high = nullptr;
  probe->stack_bounds = muc_task_current_stack_bounds(&low, &high);
  int value = 0;
  MucTask* child = nullptr;
  if (muc_task_spawn(thread_child_entry, &value, 0, &child) == MUC_TASK_OK &&
      muc_task_join(child, nullptr) == MUC_TASK_OK) {
    probe->child_ok = value;
  }
  probe->ran.store(1);
}

int thread_drop_calls = 0;

void thread_drop_hook(void* payload) {
  (void)payload;
  thread_drop_calls += 1;
}

void thread_exception_entry(void* argument) {
  (void)argument;
  static int descriptor_storage = 0;
  static int payload_storage = 0;
  muc_task_set_exception_drop(&descriptor_storage, &payload_storage, thread_drop_hook);
}

}  // namespace

MU_TEST(task, thread_spawn_join_hosts_root_task) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ThreadProbe probe;
  void* handle = muc_rt_thread_spawn(thread_probe_entry, &probe, nullptr);
  CHECK(handle != nullptr);
  CHECK_EQ(muc_rt_thread_is_finished(handle), 0);
  probe.release.store(1);
  const void* exception_type = nullptr;
  void* exception_payload = nullptr;
  void (*exception_drop)(void*) = nullptr;
  CHECK_EQ(muc_rt_thread_join(handle, &exception_type, &exception_payload,
                              &exception_drop), MUC_TASK_OK);
  CHECK_EQ(probe.ran.load(), 1);
  CHECK(probe.current != nullptr);
  CHECK(probe.task_id >= 2u);
  CHECK(probe.task_id != muc_task_current_id());
  CHECK(probe.os_id != 0u);
  CHECK(probe.os_id != muc_rt_thread_current_id());
  CHECK_EQ(probe.stack_bounds, 1);
  CHECK_EQ(probe.child_ok, 5);
  CHECK_EQ(exception_type, nullptr);
  CHECK_EQ(exception_payload, nullptr);
  CHECK_EQ(exception_drop, nullptr);
  muc_task_runtime_shutdown();
}

namespace {

struct ThreadSyncProbe {
  MucTaskMutex mutex;
  MucTaskCondvar cv;
  int wake_ready = 0;
  int value = 0;
  int result = 0;
  int increments = 0;
};

void thread_sync_waiter_entry(void* argument) {
  auto* probe = static_cast<ThreadSyncProbe*>(argument);
  muc_task_mutex_lock(&probe->mutex);
  __atomic_fetch_add(&probe->wake_ready, 1, __ATOMIC_RELEASE);
  while (probe->value == 0) muc_task_condvar_wait(&probe->cv, &probe->mutex);
  probe->result = probe->value;
  muc_task_mutex_unlock(&probe->mutex);
  for (int i = 0; i < 200; ++i) {
    muc_task_mutex_lock(&probe->mutex);
    probe->increments += 1;
    muc_task_mutex_unlock(&probe->mutex);
  }
}

void thread_sync_signaler_entry(void* argument) {
  auto* probe = static_cast<ThreadSyncProbe*>(argument);
  muc_task_mutex_lock(&probe->mutex);
  probe->value = 11;
  muc_task_condvar_signal(&probe->cv);
  muc_task_mutex_unlock(&probe->mutex);
  for (int i = 0; i < 200; ++i) {
    muc_task_mutex_lock(&probe->mutex);
    probe->increments += 1;
    muc_task_mutex_unlock(&probe->mutex);
  }
}

}  // namespace

MU_TEST(task, thread_roots_block_on_task_mutex_and_condvar) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ThreadSyncProbe probe{};
  muc_task_mutex_init(&probe.mutex);
  muc_task_condvar_init(&probe.cv);
  void* waiter = muc_rt_thread_spawn(thread_sync_waiter_entry, &probe, nullptr);
  CHECK(waiter != nullptr);
  while (__atomic_load_n(&probe.wake_ready, __ATOMIC_ACQUIRE) == 0) {
    std::this_thread::yield();
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  void* signaler = muc_rt_thread_spawn(thread_sync_signaler_entry, &probe, nullptr);
  CHECK(signaler != nullptr);
  CHECK_EQ(muc_rt_thread_join(signaler, nullptr, nullptr, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_rt_thread_join(waiter, nullptr, nullptr, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.result, 11);
  CHECK_EQ(probe.increments, 400);
  muc_task_runtime_shutdown();
}

MU_TEST(task, thread_join_transfers_boundary_exception_record) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  void* handle = muc_rt_thread_spawn(thread_exception_entry, nullptr, nullptr);
  CHECK(handle != nullptr);
  const void* exception_type = nullptr;
  void* exception_payload = nullptr;
  void (*exception_drop)(void*) = nullptr;
  CHECK_EQ(muc_rt_thread_join(handle, &exception_type, &exception_payload,
                              &exception_drop), MUC_TASK_OK);
  CHECK(exception_type != nullptr);
  CHECK(exception_payload != nullptr);
  CHECK(exception_drop == thread_drop_hook);
  exception_drop(exception_payload);
  CHECK_EQ(thread_drop_calls, 1);
  muc_task_runtime_shutdown();
}

namespace {

struct WaitAddressProbe {
  uint32_t* word = nullptr;
  std::atomic<int>* ready = nullptr;
  std::atomic<int>* finished = nullptr;
};

void wait_address_entry(void* argument) {
  auto* probe = static_cast<WaitAddressProbe*>(argument);
  probe->ready->fetch_add(1);
  while (__atomic_load_n(probe->word, __ATOMIC_ACQUIRE) == 0) {
    if (muc_rt_wait32(probe->word, 0, -1) != MUC_WAIT_OK) return;
  }
  probe->finished->fetch_add(1);
}

}  // namespace

MU_TEST(task, wait32_wakes_only_waiters_on_the_same_address) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  alignas(8) std::uint32_t storage[65] = {};
  std::uint32_t* first_word = &storage[0];
  std::uint32_t* second_word = &storage[64];
  CHECK_EQ((((uintptr_t)first_word >> 2) & 63u),
           (((uintptr_t)second_word >> 2) & 63u));
  std::atomic<int> ready{0};
  std::atomic<int> finished_first{0};
  std::atomic<int> finished_second{0};
  WaitAddressProbe first_probe{first_word, &ready, &finished_first};
  WaitAddressProbe second_probe{second_word, &ready, &finished_second};
  MucTask* first = nullptr;
  MucTask* second = nullptr;
  CHECK_EQ(muc_task_spawn(wait_address_entry, &first_probe, 0, &first), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(wait_address_entry, &second_probe, 0, &second), MUC_TASK_OK);
  for (int i = 0; i < 100 && ready.load() < 2; ++i) muc_task_yield();
  CHECK_EQ(ready.load(), 2);
  muc_task_yield();
  muc_task_yield();
  __atomic_store_n(first_word, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(first_word, 1);
  muc_task_yield();
  CHECK_EQ(finished_first.load(), 1);
  CHECK_EQ(finished_second.load(), 0);
  __atomic_store_n(second_word, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(second_word, 1);
  muc_task_yield();
  CHECK_EQ(finished_second.load(), 1);
  CHECK_EQ(muc_task_join(first, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(second, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}

namespace {

struct TimedWaitProbe {
  alignas(8) std::uint32_t word = 0;
  int status = -1;
  double elapsed_ms = 0.0;
};

void timed_wait_entry(void* argument) {
  auto* probe = static_cast<TimedWaitProbe*>(argument);
  const auto start = std::chrono::steady_clock::now();
  probe->status =
      static_cast<int>(muc_rt_wait32(&probe->word, 0, 20ll * 1000ll * 1000ll));
  const auto end = std::chrono::steady_clock::now();
  probe->elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();
}

struct SleepOrderProbe {
  std::atomic<int> ran_b{0};
  int a_saw_b_after_sleep = 0;
};

void sleep_order_a_entry(void* argument) {
  auto* probe = static_cast<SleepOrderProbe*>(argument);
  muc_task_sleep_ns(20ll * 1000ll * 1000ll);
  probe->a_saw_b_after_sleep = probe->ran_b.load();
}

void sleep_order_b_entry(void* argument) {
  auto* probe = static_cast<SleepOrderProbe*>(argument);
  probe->ran_b.store(1);
}

struct WaitManyProbe {
  alignas(8) std::uint32_t first = 0;
  alignas(8) std::uint32_t second = 0;
  alignas(8) std::uint32_t cancel = 0;
  std::atomic<int> entered{0};
  int status = -1;
  size_t out_index = 99;
  int use_cancel = 0;
};

void wait_many_entry(void* argument) {
  auto* probe = static_cast<WaitManyProbe*>(argument);
  probe->entered.fetch_add(1);
  MucWaitWord words[2];
  words[0].address = &probe->first;
  words[0].expected = 0;
  words[1].address = &probe->second;
  words[1].expected = 0;
  const uint32_t* cancel = probe->use_cancel != 0 ? &probe->cancel : nullptr;
  probe->status =
      static_cast<int>(muc_rt_wait_many(words, 2, -1, cancel, &probe->out_index));
}

}  // namespace

MU_TEST(task, wait32_timeout_parks_task_and_returns_timeout) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  TimedWaitProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(timed_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_TIMEOUT));
  CHECK(probe.elapsed_ms >= 5.0);
  muc_task_runtime_shutdown();
}

MU_TEST(task, sleep_parks_task_and_other_tasks_run) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  SleepOrderProbe probe;
  MucTask* sleeper = nullptr;
  MucTask* runner = nullptr;
  CHECK_EQ(muc_task_spawn(sleep_order_a_entry, &probe, 0, &sleeper), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(sleep_order_b_entry, &probe, 0, &runner), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(sleeper, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(runner, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.a_saw_b_after_sleep, 1);
  muc_task_runtime_shutdown();
}

MU_TEST(task, wait_many_returns_woken_word_index) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  WaitManyProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(wait_many_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_yield();  // lets the waiter register and park
  CHECK_EQ(probe.entered.load(), 1);
  __atomic_store_n(&probe.second, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.second, -1);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(probe.out_index, static_cast<size_t>(1));
  muc_task_runtime_shutdown();
}

MU_TEST(task, wait_many_cancel_word_wakes_with_canceled) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  WaitManyProbe probe;
  probe.use_cancel = 1;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(wait_many_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_yield();  // lets the waiter register and park
  CHECK_EQ(probe.entered.load(), 1);
  __atomic_store_n(&probe.cancel, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.cancel, -1);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_CANCELED));
  muc_task_runtime_shutdown();
}

namespace {

struct DeepStackProbe {
  int result = -1;
  size_t before = 0;
  size_t after = 0;
};

// Touches 4 KiB of stack per frame so the recursion must cross the initial commit chunk
// (64 KiB) and trigger demand-commit growth. `muc_task_stack_check()` is what generated
// Mulan code calls at every function entry; C frames do not have that hook.
int deep_stack_recurse(int depth, DeepStackProbe* probe) {
  muc_task_stack_check();
  volatile char frame[4096];
  frame[0] = static_cast<char>(depth & 0x7f);
  if (depth <= 0) {
    probe->after = muc_task_current_stack_remaining();
    return frame[0];
  }
  const int child = deep_stack_recurse(depth - 1, probe);
  return child + (frame[0] != 0 ? 1 : 0);
}

void deep_stack_entry(void* argument) {
  auto* probe = static_cast<DeepStackProbe*>(argument);
  probe->before = muc_task_current_stack_remaining();
  probe->result = deep_stack_recurse(40, probe);
}

struct PoolReuseProbe {
  int ran = 0;
};

void pool_reuse_entry(void* argument) {
  auto* probe = static_cast<PoolReuseProbe*>(argument);
  probe->ran += 1;
}

}  // namespace

MU_TEST(task, demand_commit_grows_stack_beyond_initial_chunk) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  DeepStackProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(deep_stack_entry, &probe, 256 * 1024, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK(probe.result > 0);
  CHECK(probe.before > probe.after);
  CHECK(probe.before - probe.after >= 100u * 1024u);
  muc_task_runtime_shutdown();
}

MU_TEST(task, stack_pool_reuses_freed_stacks) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  PoolReuseProbe probe;
  // Warm the pool, then spawn/join repeatedly; the second wave reuses cached stacks.
  for (int wave = 0; wave < 4; ++wave) {
    for (int i = 0; i < 50; ++i) {
      MucTask* task = nullptr;
      CHECK_EQ(muc_task_spawn(pool_reuse_entry, &probe, 64 * 1024, &task), MUC_TASK_OK);
      CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
    }
  }
  CHECK_EQ(probe.ran, 200);
  muc_task_runtime_shutdown();
}

namespace {

struct PreemptProbe {
  std::atomic<int> done{0};
  std::atomic<int> polls{0};
  int spinner_saw_done = 0;
};

void preempt_spinner_entry(void* argument) {
  auto* probe = static_cast<PreemptProbe*>(argument);
  // Bounded so a broken preemption fails the test instead of hanging.
  for (int i = 0; i < 20000000; ++i) {
    muc_task_stack_check();  // what generated Mulan function entries call
    probe->polls.fetch_add(1, std::memory_order_relaxed);
    if (probe->done.load(std::memory_order_acquire) != 0) {
      probe->spinner_saw_done = 1;
      return;
    }
  }
}

void preempt_setter_entry(void* argument) {
  auto* probe = static_cast<PreemptProbe*>(argument);
  probe->done.store(1, std::memory_order_release);
}

}  // namespace

MU_TEST(task, preemption_yields_cpu_bound_task_to_others) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  PreemptProbe probe;
  MucTask* spinner = nullptr;
  MucTask* setter = nullptr;
  CHECK_EQ(muc_task_spawn(preempt_spinner_entry, &probe, 0, &spinner), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(preempt_setter_entry, &probe, 0, &setter), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(spinner, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(setter, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.spinner_saw_done, 1);
  CHECK(probe.polls.load() > 0);
  muc_task_runtime_shutdown();
}

namespace {

struct BlockingProbe {
  alignas(8) std::uint32_t started = 0;
  alignas(8) std::uint32_t release = 0;
  alignas(8) std::uint32_t completed = 0;
  std::atomic<int> other_task_ran{0};
  std::atomic<int> released_count{0};
};

void blocking_gate_job(void* argument) {
  auto* probe = static_cast<BlockingProbe*>(argument);
  __atomic_fetch_add(&probe->started, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe->started, -1);
  while (__atomic_load_n(&probe->release, __ATOMIC_ACQUIRE) == 0u) {
    if (muc_rt_wait32(&probe->release, 0u, -1) != MUC_WAIT_OK) break;
  }
  __atomic_fetch_add(&probe->completed, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe->completed, -1);
}

void blocking_job_release_callback(void* argument) {
  auto* probe = static_cast<BlockingProbe*>(argument);
  probe->released_count.fetch_add(1);
}

void blocking_other_task_entry(void* argument) {
  static_cast<BlockingProbe*>(argument)->other_task_ran.fetch_add(1);
}

bool wait_until_at_least(std::uint32_t* word, std::uint32_t target) {
  for (int attempt = 0; attempt < 200; ++attempt) {
    const std::uint32_t observed = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    if (observed >= target) return true;
    const MucWaitStatus status = muc_rt_wait32(word, observed, 50ll * 1000ll * 1000ll);
    if (status == MUC_WAIT_INVALID) return false;
  }
  return __atomic_load_n(word, __ATOMIC_ACQUIRE) >= target;
}

}  // namespace

MU_TEST(task, blocking_pool_runs_job_off_carrier) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  BlockingProbe probe;
  CHECK_EQ(muc_task_blocking_spawn(blocking_gate_job, &probe,
                                   blocking_job_release_callback),
           MUC_TASK_OK);
  CHECK(wait_until_at_least(&probe.started, 1u));
  // The carrier stays available: a normal task runs and joins while the pool thread blocks.
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(blocking_other_task_entry, &probe, 0, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.other_task_ran.load(), 1);
  __atomic_store_n(&probe.release, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.release, -1);
  CHECK(wait_until_at_least(&probe.completed, 1u));
  muc_task_runtime_shutdown();
  CHECK_EQ(probe.released_count.load(), 1);
}

MU_TEST(task, blocking_pool_grows_for_parallel_jobs) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  BlockingProbe probe;
  for (int i = 0; i < 4; ++i) {
    CHECK_EQ(muc_task_blocking_spawn(blocking_gate_job, &probe, nullptr), MUC_TASK_OK);
  }
  CHECK(wait_until_at_least(&probe.started, 4u));
  __atomic_store_n(&probe.release, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.release, -1);
  CHECK(wait_until_at_least(&probe.completed, 4u));
  muc_task_runtime_shutdown();
}

namespace {

struct ReactorProbe {
  uint64_t key = 0;
  int64_t timeout_ns = -1;
  int status = -1;
};

void reactor_wait_entry(void* argument) {
  auto* probe = static_cast<ReactorProbe*>(argument);
  probe->status = static_cast<int>(muc_rt_io_wait(probe->key, probe->timeout_ns));
}

}  // namespace

MU_TEST(task, reactor_io_wait_validates_arguments) {
  CHECK_EQ(muc_rt_io_wait(0, -1), MUC_WAIT_INVALID);
#if defined(_WIN32)
  CHECK_EQ(muc_rt_io_watch_fd(0, 5), MUC_TASK_ERR_INVALID_ARGUMENT);
#endif
}

MU_TEST(task, reactor_wait_wakes_on_completion) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ReactorProbe probe;
  probe.key = 7;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(reactor_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_yield();  // task runs and parks in muc_rt_io_wait
  muc_rt_io_complete(7);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_OK));
  muc_task_runtime_shutdown();
}

MU_TEST(task, reactor_wait_times_out) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ReactorProbe probe;
  probe.key = 9;
  probe.timeout_ns = 20ll * 1000ll * 1000ll;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(reactor_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_TIMEOUT));
  muc_task_runtime_shutdown();
}

MU_TEST(task, reactor_wait_only_wakes_matching_key) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ReactorProbe first;
  first.key = 11;
  ReactorProbe second;
  second.key = 22;
  MucTask* first_task = nullptr;
  MucTask* second_task = nullptr;
  CHECK_EQ(muc_task_spawn(reactor_wait_entry, &first, 0, &first_task), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(reactor_wait_entry, &second, 0, &second_task), MUC_TASK_OK);
  muc_task_yield();  // both tasks run and park in muc_rt_io_wait
  muc_rt_io_complete(22);
  CHECK_EQ(muc_task_join(second_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(second.status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(first.status, -1);  // still waiting: key 11 was not completed
  muc_rt_io_complete(11);
  CHECK_EQ(muc_task_join(first_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(first.status, static_cast<int>(MUC_WAIT_OK));
  muc_task_runtime_shutdown();
}

namespace {

struct IoExProbe {
  uint64_t key = 0;
  int64_t timeout_ns = -1;
  MucIoCompletion completion{};
  int status = -1;
};

void io_ex_wait_entry(void* argument) {
  auto* probe = static_cast<IoExProbe*>(argument);
  probe->status =
      static_cast<int>(muc_rt_io_wait_ex(probe->key, probe->timeout_ns, &probe->completion));
}

}  // namespace

MU_TEST(task, reactor_wait_ex_times_out_with_zeroed_details) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  IoExProbe probe;
  probe.key = 61;
  probe.timeout_ns = 15ll * 1000ll * 1000ll;
  // Pre-fill the output to verify it is zeroed when the wait times out.
  probe.completion.bytes = 99;
  probe.completion.error = 7;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(io_ex_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_TIMEOUT));
  CHECK_EQ(probe.completion.bytes, 0ull);
  CHECK_EQ(probe.completion.error, 0u);
  CHECK_EQ(probe.completion.overlapped, static_cast<void*>(nullptr));
  muc_task_runtime_shutdown();
}

#if defined(_WIN32)
namespace {

bool make_temp_file_path(wchar_t* out, DWORD capacity) {
  wchar_t dir[MAX_PATH];
  const DWORD length = GetTempPathW(MAX_PATH, dir);
  if (length == 0 || length >= MAX_PATH) return false;
  const int written = swprintf(out, capacity, L"%smuc-reactor-%lu.tmp", dir,
                               (unsigned long)GetCurrentProcessId());
  return written > 0 && static_cast<DWORD>(written) < capacity;
}

}  // namespace

MU_TEST(task, reactor_submit_delivers_overlapped_details) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  IoExProbe probe;
  probe.key = 21;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(io_ex_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_yield();  // waiter registers on key 21 and parks
  OVERLAPPED overlapped;
  memset(&overlapped, 0, sizeof(overlapped));
  CHECK_EQ(muc_rt_io_submit(21, &overlapped, 17u), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(probe.completion.bytes, static_cast<uint64_t>(17));
  CHECK_EQ(probe.completion.error, 0u);
  CHECK_EQ(probe.completion.overlapped, static_cast<void*>(&overlapped));
  muc_task_runtime_shutdown();
}

MU_TEST(task, reactor_overlapped_file_io_wakes_waiter_with_details) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  wchar_t path[MAX_PATH];
  CHECK(make_temp_file_path(path, MAX_PATH));
  HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_OVERLAPPED, nullptr);
  CHECK(file != INVALID_HANDLE_VALUE);
  const char payload[] = "mulan-io";
  const DWORD payload_size = 8;
  CHECK_EQ(muc_rt_io_register_handle(file, 33), MUC_TASK_OK);

  // Overlapped write: the completion packet carries the OVERLAPPED pointer and 8 bytes.
  IoExProbe write_probe;
  write_probe.key = 33;
  MucTask* write_task = nullptr;
  CHECK_EQ(muc_task_spawn(io_ex_wait_entry, &write_probe, 0, &write_task), MUC_TASK_OK);
  muc_task_yield();
  OVERLAPPED write_ov;
  memset(&write_ov, 0, sizeof(write_ov));
  const BOOL wrote = WriteFile(file, payload, payload_size, nullptr, &write_ov);
  CHECK(wrote != FALSE || GetLastError() == ERROR_IO_PENDING);
  CHECK_EQ(muc_task_join(write_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(write_probe.status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(write_probe.completion.bytes, static_cast<uint64_t>(payload_size));
  CHECK_EQ(write_probe.completion.error, 0u);
  CHECK_EQ(write_probe.completion.overlapped, static_cast<void*>(&write_ov));

  // Overlapped read back from offset 0 (OVERLAPPED.Offset is zeroed).
  IoExProbe read_probe;
  read_probe.key = 33;
  MucTask* read_task = nullptr;
  CHECK_EQ(muc_task_spawn(io_ex_wait_entry, &read_probe, 0, &read_task), MUC_TASK_OK);
  muc_task_yield();
  OVERLAPPED read_ov;
  memset(&read_ov, 0, sizeof(read_ov));
  char buffer[16] = {0};
  const BOOL read_ok = ReadFile(file, buffer, payload_size, nullptr, &read_ov);
  CHECK(read_ok != FALSE || GetLastError() == ERROR_IO_PENDING);
  CHECK_EQ(muc_task_join(read_task, nullptr), MUC_TASK_OK);
  CHECK_EQ(read_probe.status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(read_probe.completion.bytes, static_cast<uint64_t>(payload_size));
  CHECK_EQ(read_probe.completion.error, 0u);
  CHECK_EQ(read_probe.completion.overlapped, static_cast<void*>(&read_ov));
  CHECK(memcmp(buffer, payload, payload_size) == 0);

  CloseHandle(file);
  DeleteFileW(path);
  muc_task_runtime_shutdown();
}

MU_TEST(task, reactor_cancelled_overlapped_reports_aborted_error) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  wchar_t pipe_name[128];
  const int name_len = swprintf(pipe_name, 128, L"\\\\.\\pipe\\muc-reactor-%lu",
                                (unsigned long)GetCurrentProcessId());
  CHECK(name_len > 0);
  HANDLE server = CreateNamedPipeW(
      pipe_name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, nullptr);
  CHECK(server != INVALID_HANDLE_VALUE);
  CHECK_EQ(muc_rt_io_register_handle(server, 44), MUC_TASK_OK);

  IoExProbe probe;
  probe.key = 44;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(io_ex_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_yield();
  OVERLAPPED connect_ov;
  memset(&connect_ov, 0, sizeof(connect_ov));
  // No client ever connects: ConnectNamedPipe pends until cancelled.
  const BOOL connected = ConnectNamedPipe(server, &connect_ov);
  CHECK(connected == FALSE);
  CHECK_EQ(GetLastError(), static_cast<DWORD>(ERROR_IO_PENDING));
  CHECK(CancelIoEx(server, &connect_ov) != FALSE);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(probe.completion.error, static_cast<uint32_t>(ERROR_OPERATION_ABORTED));
  CHECK_EQ(probe.completion.overlapped, static_cast<void*>(&connect_ov));

  CloseHandle(server);
  muc_task_runtime_shutdown();
}
#endif

MU_TEST(task, reactor_submit_api_validates_arguments) {
  CHECK_EQ(muc_rt_io_submit(0, nullptr, 0), MUC_TASK_ERR_INVALID_ARGUMENT);
  CHECK_EQ(muc_rt_io_register_handle(nullptr, 5), MUC_TASK_ERR_INVALID_ARGUMENT);
  CHECK_EQ(muc_rt_io_register_handle(reinterpret_cast<void*>(static_cast<uintptr_t>(1)), 0),
           MUC_TASK_ERR_INVALID_ARGUMENT);
  CHECK_EQ(muc_rt_io_wait_ex(0, -1, nullptr), MUC_WAIT_INVALID);
#if !defined(_WIN32)
  CHECK_EQ(muc_rt_io_submit(5, nullptr, 0), MUC_TASK_ERR_INVALID_ARGUMENT);
  CHECK_EQ(muc_rt_io_register_handle(reinterpret_cast<void*>(static_cast<uintptr_t>(1)), 5),
           MUC_TASK_ERR_INVALID_ARGUMENT);
#endif
}

namespace {

struct CancelProbe {
  alignas(8) std::uint32_t word = 0;
  int status = -1;
};

void cancel_wait_entry(void* argument) {
  auto* probe = static_cast<CancelProbe*>(argument);
  probe->status = static_cast<int>(muc_rt_wait32(&probe->word, 0, -1));
}

struct DetachProbe {
  std::atomic<int> ran{0};
};

void detach_entry(void* argument) {
  static_cast<DetachProbe*>(argument)->ran.fetch_add(1);
}

}  // namespace

MU_TEST(task, cancel_wakes_wait_with_canceled) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  CancelProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(cancel_wait_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_yield();  // task parks in wait32
  CHECK_EQ(muc_task_is_finished(task), 0);
  muc_task_cancel(task);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, static_cast<int>(MUC_WAIT_CANCELED));
  muc_task_runtime_shutdown();
}

MU_TEST(task, detached_task_frees_itself_before_shutdown) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  DetachProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(detach_entry, &probe, 0, &task), MUC_TASK_OK);
  muc_task_detach(task);
  for (int i = 0; i < 100000 && probe.ran.load() == 0; ++i) muc_task_yield();
  CHECK_EQ(probe.ran.load(), 1);
  // The detached record must already be released; shutdown aborts on live tasks.
  muc_task_runtime_shutdown();
}


namespace {

std::atomic<void*> g_thread_retry_handle{nullptr};
std::atomic<int> g_thread_retry_phase{0};

struct RetryProbe {
  int self_join_status = 0;
  int ran = 0;
};

void retry_thread_entry(void* argument) {
  auto* probe = static_cast<RetryProbe*>(argument);
  while (g_thread_retry_phase.load(std::memory_order_acquire) == 0) {
  }
  void* handle = g_thread_retry_handle.load(std::memory_order_acquire);
  probe->self_join_status = (int)muc_rt_thread_join(handle, nullptr, nullptr, nullptr);
  probe->ran = 1;
  g_thread_retry_phase.store(2, std::memory_order_release);
}

}  // namespace

MU_TEST(task, thread_self_join_rejected_and_handle_stays_usable) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  g_thread_retry_handle.store(nullptr);
  g_thread_retry_phase.store(0);
  RetryProbe probe;
  void* handle = muc_rt_thread_spawn(retry_thread_entry, &probe, nullptr);
  CHECK(handle != nullptr);
  g_thread_retry_handle.store(handle, std::memory_order_release);
  g_thread_retry_phase.store(1, std::memory_order_release);
  for (int i = 0; i < 1000000 && g_thread_retry_phase.load(std::memory_order_acquire) != 2;
       ++i) {
    std::this_thread::yield();
  }
  CHECK_EQ(g_thread_retry_phase.load(std::memory_order_acquire), 2);
  CHECK_EQ(probe.self_join_status, (int)MUC_TASK_ERR_BUSY);
  CHECK_EQ(probe.ran, 1);
  CHECK_EQ(muc_rt_thread_join(handle, nullptr, nullptr, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}

namespace {

std::atomic<void*> g_join_cancel_handle{nullptr};

struct JoinCancelProbe {
  std::atomic<int> release{0};
  int ran = 0;
  int status = -1;
};

void join_cancel_thread_entry(void* argument) {
  auto* probe = static_cast<JoinCancelProbe*>(argument);
  while (probe->release.load(std::memory_order_acquire) == 0) {
    std::this_thread::yield();
  }
  probe->ran = 1;
}

void join_cancel_task_entry(void* argument) {
  auto* probe = static_cast<JoinCancelProbe*>(argument);
  void* handle = g_join_cancel_handle.load(std::memory_order_acquire);
  probe->status = (int)muc_rt_thread_join(handle, nullptr, nullptr, nullptr);
}

}  // namespace

MU_TEST(task, cancelled_thread_join_returns_busy_and_keeps_handle) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  JoinCancelProbe probe;
  void* handle = muc_rt_thread_spawn(join_cancel_thread_entry, &probe, nullptr);
  CHECK(handle != nullptr);
  g_join_cancel_handle.store(handle, std::memory_order_release);
  MucTask* waiter = nullptr;
  CHECK_EQ(muc_task_spawn(join_cancel_task_entry, &probe, 0, &waiter), MUC_TASK_OK);
  muc_task_yield();  // waiter parks in muc_rt_wait32 on handle->finished
  CHECK_EQ(muc_task_is_finished(waiter), 0);
  CHECK_EQ(probe.status, -1);
  muc_task_cancel(waiter);
  CHECK_EQ(muc_task_join(waiter, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.status, (int)MUC_TASK_ERR_BUSY);
  CHECK_EQ(probe.ran, 0);
  // The cancelled join must not consume the handle: release the thread and join again.
  probe.release.store(1, std::memory_order_release);
  CHECK_EQ(muc_rt_thread_join(handle, nullptr, nullptr, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.ran, 1);
  muc_task_runtime_shutdown();
}

namespace {

struct FinishWordProbe {
  alignas(8) std::uint32_t gate = 0;
  const uint32_t* word = nullptr;
  int timeout_status = -1;
  int wait_status = -1;
  size_t index = 99;
};

void finish_word_gate_entry(void* argument) {
  auto* probe = static_cast<FinishWordProbe*>(argument);
  while (__atomic_load_n(&probe->gate, __ATOMIC_ACQUIRE) == 0u) {
    muc_rt_wait32(&probe->gate, 0u, -1);
  }
}

void finish_word_waiter_entry(void* argument) {
  auto* probe = static_cast<FinishWordProbe*>(argument);
  MucWaitWord wait;
  wait.address = const_cast<uint32_t*>(probe->word);
  wait.expected = 0;
  probe->timeout_status = static_cast<int>(
      muc_rt_wait_many(&wait, 1, 5ll * 1000ll * 1000ll, nullptr, &probe->index));
  probe->wait_status =
      static_cast<int>(muc_rt_wait_many(&wait, 1, -1, nullptr, &probe->index));
}

}  // namespace

MU_TEST(task, finish_word_becomes_one_at_completion) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  FinishWordProbe probe;
  MucTask* gate = nullptr;
  CHECK_EQ(muc_task_spawn(finish_word_gate_entry, &probe, 0, &gate), MUC_TASK_OK);
  probe.word = muc_task_finish_word(gate);
  CHECK(probe.word != nullptr);
  MucTask* waiter = nullptr;
  CHECK_EQ(muc_task_spawn(finish_word_waiter_entry, &probe, 0, &waiter), MUC_TASK_OK);
  for (int i = 0; i < 1000 && probe.timeout_status == -1; ++i) muc_task_yield();
  if (probe.timeout_status == -1) {
    // The waiter is parked on its 5 ms deadline; let it expire, then pump the carrier.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    for (int i = 0; i < 1000 && probe.timeout_status == -1; ++i) muc_task_yield();
  }
  CHECK_EQ(probe.timeout_status, static_cast<int>(MUC_WAIT_TIMEOUT));
  CHECK_EQ(static_cast<int>(__atomic_load_n(probe.word, __ATOMIC_ACQUIRE)), 0);
  __atomic_store_n(&probe.gate, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.gate, -1);
  for (int i = 0; i < 1000000 && muc_task_is_finished(gate) == 0; ++i) muc_task_yield();
  CHECK_EQ(muc_task_is_finished(gate), 1);
  CHECK_EQ(static_cast<int>(__atomic_load_n(probe.word, __ATOMIC_ACQUIRE)), 1);
  CHECK_EQ(muc_task_join(gate, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(waiter, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.wait_status, static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(probe.index, static_cast<size_t>(0));
  muc_task_runtime_shutdown();
}

namespace {

struct BlockingFinishProbe {
  alignas(8) std::uint32_t gate = 0;
  std::uint32_t started = 0;
};

void blocking_finish_job(void* argument) {
  auto* probe = static_cast<BlockingFinishProbe*>(argument);
  __atomic_store_n(&probe->started, 1u, __ATOMIC_RELEASE);
  while (__atomic_load_n(&probe->gate, __ATOMIC_ACQUIRE) == 0u) {
    muc_rt_wait32(&probe->gate, 0u, -1);
  }
}

}  // namespace

MU_TEST(task, blocking_job_finish_word_wakes_waiter) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  BlockingFinishProbe probe;
  void* job = muc_task_blocking_spawn_handle(blocking_finish_job, &probe, nullptr);
  CHECK(job != nullptr);
  CHECK(wait_until_at_least(&probe.started, 1u));
  const uint32_t* word = muc_task_blocking_finish_word(job);
  CHECK(word != nullptr);
  MucWaitWord wait;
  wait.address = const_cast<uint32_t*>(word);
  wait.expected = 0;
  size_t index = 7;
  CHECK_EQ(
      static_cast<int>(muc_rt_wait_many(&wait, 1, 5ll * 1000ll * 1000ll, nullptr, &index)),
      static_cast<int>(MUC_WAIT_TIMEOUT));
  __atomic_store_n(&probe.gate, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.gate, -1);
  CHECK_EQ(static_cast<int>(
               muc_rt_wait_many(&wait, 1, 5000ll * 1000ll * 1000ll, nullptr, &index)),
           static_cast<int>(MUC_WAIT_OK));
  CHECK_EQ(muc_task_blocking_join(job, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}

MU_TEST(task, local_slot_writes_before_init_migrate_to_main_root) {
  CHECK_EQ(muc_task_runtime_is_initialized(), 0);
  int marker = 0;
  CHECK_EQ(muc_task_local_get(), nullptr);
  muc_task_local_set(&marker);
  CHECK_EQ(muc_task_local_get(), static_cast<void*>(&marker));
  CHECK_EQ(init_single(), MUC_TASK_OK);
  CHECK_EQ(muc_task_local_get(), static_cast<void*>(&marker));
  muc_task_runtime_shutdown();
  CHECK_EQ(muc_task_local_get(), nullptr);
}

namespace {

struct BlockingCancelProbe {
  uint32_t gate = 0;
  int join_status = -999;
  void* job = nullptr;
};

void blocking_cancel_job(void* argument) {
  auto* probe = static_cast<BlockingCancelProbe*>(argument);
  while (__atomic_load_n(&probe->gate, __ATOMIC_ACQUIRE) == 0u) {
    muc_rt_wait32(&probe->gate, 0u, 20ll * 1000ll * 1000ll);
  }
}

void blocking_cancel_waiter(void* argument) {
  auto* probe = static_cast<BlockingCancelProbe*>(argument);
  probe->join_status = (int)muc_task_blocking_join(probe->job, nullptr);
}

}  // namespace

MU_TEST(task, blocking_join_in_canceled_task_returns_busy) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  BlockingCancelProbe probe;
  probe.job = muc_task_blocking_spawn_handle(blocking_cancel_job, &probe, nullptr);
  CHECK(probe.job != nullptr);
  MucTask* waiter = nullptr;
  CHECK_EQ(muc_task_spawn(blocking_cancel_waiter, &probe, 0, &waiter), MUC_TASK_OK);
  muc_task_yield();  // waiter parks in muc_task_blocking_join's wait32
  muc_task_cancel(waiter);
  CHECK_EQ(muc_task_join(waiter, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.join_status, (int)MUC_TASK_ERR_BUSY);
  __atomic_store_n(&probe.gate, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.gate, -1);
  CHECK_EQ(muc_task_blocking_join(probe.job, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}

namespace {

int blocking_drop_calls = 0;

void blocking_drop_hook(void* payload) {
  (void)payload;
  blocking_drop_calls += 1;
}

void blocking_exception_entry(void* argument) {
  (void)argument;
  static int descriptor_storage = 0;
  static int payload_storage = 0;
  muc_task_set_exception_drop(&descriptor_storage, &payload_storage, blocking_drop_hook);
}

void blocking_quiet_entry(void* argument) { (void)argument; }

}  // namespace

MU_TEST(task, blocking_join_null_exception_out_releases_boundary_exception) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  blocking_drop_calls = 0;
  void* job = muc_task_blocking_spawn_handle(blocking_exception_entry, nullptr, nullptr);
  CHECK(job != nullptr);
  CHECK_EQ(muc_task_blocking_join(job, nullptr), MUC_TASK_OK);
  CHECK_EQ(blocking_drop_calls, 1);
  muc_task_runtime_shutdown();
}

MU_TEST(task, blocking_worker_releases_untracked_job_exception) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  blocking_drop_calls = 0;
  CHECK_EQ(muc_task_blocking_spawn(blocking_exception_entry, nullptr, nullptr), MUC_TASK_OK);
  // The untracked job has nowhere to deliver its boundary exception: the worker must
  // release it, and the next (tracked) job must not inherit a stale record.
  for (int i = 0; i < 2000 && blocking_drop_calls == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK_EQ(blocking_drop_calls, 1);
  void* job = muc_task_blocking_spawn_handle(blocking_quiet_entry, nullptr, nullptr);
  CHECK(job != nullptr);
  MucTaskException exception{};
  CHECK_EQ(muc_task_blocking_join(job, &exception), MUC_TASK_OK);
  CHECK(exception.payload == nullptr);
  muc_task_runtime_shutdown();
}

MU_TEST(task, thread_join_null_outputs_releases_boundary_exception) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  thread_drop_calls = 0;
  void* handle = muc_rt_thread_spawn(thread_exception_entry, nullptr, nullptr);
  CHECK(handle != nullptr);
  CHECK_EQ(muc_rt_thread_join(handle, nullptr, nullptr, nullptr), MUC_TASK_OK);
  CHECK_EQ(thread_drop_calls, 1);
  muc_task_runtime_shutdown();
}

namespace {

void set_blocking_threads_env(const char* value) {
#if defined(_WIN32)
  _putenv_s("MUC_BLOCKING_THREADS", value);
#else
  setenv("MUC_BLOCKING_THREADS", value, 1);
#endif
}

void clear_blocking_threads_env() {
#if defined(_WIN32)
  _putenv_s("MUC_BLOCKING_THREADS", "");
#else
  unsetenv("MUC_BLOCKING_THREADS");
#endif
}

struct BlockingGrowthProbe {
  alignas(8) std::uint32_t a_started = 0;
  alignas(8) std::uint32_t a_release = 0;
  alignas(8) std::uint32_t b_started = 0;
};

void blocking_growth_waiter_job(void* argument) {
  auto* probe = static_cast<BlockingGrowthProbe*>(argument);
  __atomic_fetch_add(&probe->a_started, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe->a_started, -1);
  while (__atomic_load_n(&probe->a_release, __ATOMIC_ACQUIRE) == 0u) {
    if (muc_rt_wait32(&probe->a_release, 0u, -1) != MUC_WAIT_OK) break;
  }
}

void blocking_growth_setter_job(void* argument) {
  auto* probe = static_cast<BlockingGrowthProbe*>(argument);
  __atomic_store_n(&probe->b_started, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe->b_started, -1);
}

int blocking_local_marker = 0;

void blocking_set_local_job(void* argument) {
  (void)argument;
  muc_task_local_set(&blocking_local_marker);
}

void blocking_read_local_job(void* argument) {
  *static_cast<int*>(argument) = (muc_task_local_get() == nullptr) ? 1 : 0;
}

struct DetachedExceptionProbe {
  std::atomic<int> armed{0};
  std::atomic<int> release{0};
};

void detached_exception_holding_entry(void* argument) {
  auto* probe = static_cast<DetachedExceptionProbe*>(argument);
  static int descriptor_storage = 0;
  static int payload_storage = 0;
  muc_task_set_exception_drop(&descriptor_storage, &payload_storage, thread_drop_hook);
  probe->armed.store(1, std::memory_order_release);
  while (probe->release.load(std::memory_order_acquire) == 0) std::this_thread::yield();
}

void detached_exception_fast_entry(void* argument) {
  (void)argument;
  static int descriptor_storage = 0;
  static int payload_storage = 0;
  muc_task_set_exception_drop(&descriptor_storage, &payload_storage, thread_drop_hook);
}

}  // namespace

MU_TEST(task, blocking_pool_grows_when_queued_jobs_exceed_idle_workers) {
  // Issue #588: with a warmed idle worker, two back-to-back jobs (first blocks, second
  // quick) must still run in parallel when the pool cap allows it.
  set_blocking_threads_env("4");
  CHECK_EQ(init_single(), MUC_TASK_OK);
  void* warm = muc_task_blocking_spawn_handle(blocking_quiet_entry, nullptr, nullptr);
  CHECK(warm != nullptr);
  CHECK_EQ(muc_task_blocking_join(warm, nullptr), MUC_TASK_OK);
  // Let the pool worker return to its condvar so it is counted as idle before the burst.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  BlockingGrowthProbe probe;
  void* first = muc_task_blocking_spawn_handle(blocking_growth_waiter_job, &probe, nullptr);
  CHECK(first != nullptr);
  void* second = muc_task_blocking_spawn_handle(blocking_growth_setter_job, &probe, nullptr);
  CHECK(second != nullptr);
  CHECK(wait_until_at_least(&probe.a_started, 1u));
  // The quick job must start while the waiter job is still blocked on its gate.
  CHECK(wait_until_at_least(&probe.b_started, 1u));
  __atomic_store_n(&probe.a_release, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&probe.a_release, -1);
  CHECK_EQ(muc_task_blocking_join(first, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_blocking_join(second, nullptr), MUC_TASK_OK);
  clear_blocking_threads_env();
  muc_task_runtime_shutdown();
}

MU_TEST(task, blocking_jobs_start_with_cleared_task_local) {
  // Issue #586: each blocking job is an independent execution context. The worker root
  // task is reused across jobs, so it must not carry the previous job's task-local slot.
  set_blocking_threads_env("1");
  CHECK_EQ(init_single(), MUC_TASK_OK);
  void* first = muc_task_blocking_spawn_handle(blocking_set_local_job, nullptr, nullptr);
  CHECK(first != nullptr);
  CHECK_EQ(muc_task_blocking_join(first, nullptr), MUC_TASK_OK);
  int clear = -1;
  void* second = muc_task_blocking_spawn_handle(blocking_read_local_job, &clear, nullptr);
  CHECK(second != nullptr);
  CHECK_EQ(muc_task_blocking_join(second, nullptr), MUC_TASK_OK);
  CHECK_EQ(clear, 1);
  clear_blocking_threads_env();
  muc_task_runtime_shutdown();
}

MU_TEST(task, detached_thread_releases_boundary_exception_before_exit) {
  // Issue #587 path 1: detach happens while the thread is still running, so the thread
  // itself observes `detached` and must release its boundary exception record.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  thread_drop_calls = 0;
  DetachedExceptionProbe probe;
  void* handle = muc_rt_thread_spawn(detached_exception_holding_entry, &probe, nullptr);
  CHECK(handle != nullptr);
  for (int i = 0; i < 2000 && probe.armed.load(std::memory_order_acquire) == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK_EQ(probe.armed.load(), 1);
  muc_rt_thread_detach(handle);
  probe.release.store(1, std::memory_order_release);
  for (int i = 0; i < 2000 && thread_drop_calls == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK_EQ(thread_drop_calls, 1);
  // Let the detached thread finish freeing its handle before shutting the runtime down.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  muc_task_runtime_shutdown();
}

MU_TEST(task, detached_thread_releases_boundary_exception_after_finish) {
  // Issue #587 path 2: the thread finishes before detach; the detach call joins it and
  // must release the boundary exception record that no join receiver will ever read.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  thread_drop_calls = 0;
  void* handle = muc_rt_thread_spawn(detached_exception_fast_entry, nullptr, nullptr);
  CHECK(handle != nullptr);
  for (int i = 0; i < 2000 && muc_rt_thread_is_finished(handle) == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK_EQ(muc_rt_thread_is_finished(handle), 1);
  muc_rt_thread_detach(handle);
  CHECK_EQ(thread_drop_calls, 1);
  muc_task_runtime_shutdown();
}

MU_TEST(task, gate_lock_depth_is_tracked_in_release_builds) {
  // Issue #585: gate lock{} must raise lock_depth in release builds too, not only under
  // MUC_TASK_DEBUG; both nested depth and full release must be reflected.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  CHECK_EQ(muc_task_current_lock_depth(), 0);
  void* slot = nullptr;
  void* gate = muc_rt_gate_acquire(&slot);
  CHECK(gate != nullptr);
  CHECK_EQ(muc_task_current_lock_depth(), 1);
  void* nested = muc_rt_gate_acquire(&slot);
  CHECK(nested == gate);
  CHECK_EQ(muc_task_current_lock_depth(), 2);
  muc_rt_gate_release(nested);
  CHECK_EQ(muc_task_current_lock_depth(), 1);
  muc_rt_gate_release(gate);
  CHECK_EQ(muc_task_current_lock_depth(), 0);
  muc_rt_gate_destroy(slot);
  muc_task_runtime_shutdown();
}

namespace {

struct GatePreemptProbe {
  void* slot = nullptr;
  std::atomic<int> done{0};
  std::atomic<int> polls{0};
  int saw_done_inside_gate = 0;
  int acquire_failed = 0;
};

void gate_preempt_holder_entry(void* argument) {
  auto* probe = static_cast<GatePreemptProbe*>(argument);
  void* gate = muc_rt_gate_acquire(&probe->slot);
  if (gate == nullptr) {
    probe->acquire_failed = 1;
    return;
  }
  for (int i = 0; i < 20000000; ++i) {
    muc_task_stack_check();  // what generated Mulan function entries call
    probe->polls.fetch_add(1, std::memory_order_relaxed);
    if (probe->done.load(std::memory_order_acquire) != 0) {
      probe->saw_done_inside_gate = 1;
      break;
    }
  }
  muc_rt_gate_release(gate);
}

void gate_preempt_setter_entry(void* argument) {
  static_cast<GatePreemptProbe*>(argument)->done.store(1, std::memory_order_release);
}

}  // namespace

MU_TEST(task, gate_lock_blocks_safepoint_preemption) {
  // Issue #585 behavior: with safepoint preemption enabled, a task looping inside a gate
  // critical section must not be preempted; the setter only runs after the gate releases.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  GatePreemptProbe probe;
  MucTask* holder = nullptr;
  MucTask* setter = nullptr;
  CHECK_EQ(muc_task_spawn(gate_preempt_holder_entry, &probe, 0, &holder), MUC_TASK_OK);
  CHECK_EQ(muc_task_spawn(gate_preempt_setter_entry, &probe, 0, &setter), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(holder, nullptr), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(setter, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.acquire_failed, 0);
  CHECK_EQ(probe.saw_done_inside_gate, 0);
  CHECK(probe.polls.load() > 0);
  CHECK_EQ(probe.done.load(), 1);
  muc_rt_gate_destroy(probe.slot);
  muc_task_runtime_shutdown();
}

namespace {

struct ThreadIdProbe {
  std::atomic<int> release{0};
  std::atomic<int> ready{0};
  uint64_t current_id = 0;
};

void thread_id_probe_entry(void* argument) {
  auto* probe = static_cast<ThreadIdProbe*>(argument);
  probe->ready.store(1, std::memory_order_release);
  while (probe->release.load(std::memory_order_acquire) == 0) std::this_thread::yield();
  probe->current_id = muc_rt_thread_current_id();
}

}  // namespace

MU_TEST(task, thread_id_is_published_before_spawn_returns) {
  // Issue #591: Thread::id() must not be 0 when called right after spawn returns.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ThreadIdProbe probe;
  void* handle = muc_rt_thread_spawn(thread_id_probe_entry, &probe, nullptr);
  CHECK(handle != nullptr);
  const uint64_t published = muc_rt_thread_id_of(handle);
  CHECK(published != 0u);
  CHECK(published != muc_rt_thread_current_id());
  probe.release.store(1, std::memory_order_release);
  CHECK_EQ(muc_rt_thread_join(handle, nullptr, nullptr, nullptr), MUC_TASK_OK);
  CHECK_EQ(probe.ready.load(), 1);
  CHECK_EQ(probe.current_id, published);
  muc_task_runtime_shutdown();
}

namespace {

struct ThreadWaitPingPong {
  std::atomic<uint32_t> word_a{0};
  std::atomic<uint32_t> word_b{0};
};

void thread_wait_pingpong_entry(void* argument) {
  auto* p = static_cast<ThreadWaitPingPong*>(argument);
  for (uint32_t i = 1; i <= 200; ++i) {
    while (p->word_a.load(std::memory_order_acquire) != i) {
      (void)muc_rt_wait32(&p->word_a, i - 1, -1);
    }
    p->word_b.store(i, std::memory_order_release);
    muc_rt_wake32(&p->word_b, -1);
  }
}

}  // namespace

MU_TEST(task, thread_root_wait_wake_round_trip_does_not_poll) {
  // The Windows futex path must resolve WaitOnAddress/WakeByAddressAll (kernelbase.dll);
  // a kernel32-only lookup returned NULL and silently left OS-thread waiters on the
  // Sleep(1) poll fallback (~15.6 ms per hand-off, 200 rounds ~= 3 s). The real round trip
  // is sub-microsecond, so a wide bound still catches the fallback without being flaky.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  ThreadWaitPingPong p;
  void* handle = muc_rt_thread_spawn(thread_wait_pingpong_entry, &p, nullptr);
  CHECK(handle != nullptr);
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 1; i <= 200; ++i) {
    p.word_a.store(i, std::memory_order_release);
    muc_rt_wake32(&p.word_a, -1);
    while (p.word_b.load(std::memory_order_acquire) != i) {
      (void)muc_rt_wait32(&p.word_b, i - 1, -1);
    }
  }
  const auto end = std::chrono::steady_clock::now();
  const double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();
  CHECK_EQ(muc_rt_thread_join(handle, nullptr, nullptr, nullptr), MUC_TASK_OK);
  CHECK(elapsed_ms < 100.0);
  muc_task_runtime_shutdown();
}

namespace {

void set_watchdog_ms_env(const char* value) {
#if defined(_WIN32)
  _putenv_s("MUC_WATCHDOG_MS", value);
#else
  setenv("MUC_WATCHDOG_MS", value, 1);
#endif
}

}  // namespace

MU_TEST(task, watchdog_reports_carrier_stalled_in_non_preemptible_code) {
  // MUC_WATCHDOG_MS=40: the main root task busy-loops in plain C (no safepoint polls, so
  // no preemption) and the monitor thread must report the stuck carrier exactly once for
  // the stall episode.
  set_watchdog_ms_env("40");
  CHECK_EQ(init_single(), MUC_TASK_OK);
  const size_t before = muc_rt_watchdog_report_count();
  volatile unsigned long long sink = 0;
  const auto spin_for = [&sink](int ms) {
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - start)
               .count() < ms) {
      for (int i = 0; i < 4096; ++i) sink += static_cast<unsigned long long>(i);
    }
  };
  spin_for(250);
  const size_t after_first = muc_rt_watchdog_report_count();
  CHECK_EQ(after_first, before + 1);
  spin_for(120);
  CHECK_EQ(muc_rt_watchdog_report_count(), after_first);
  muc_task_runtime_shutdown();
  set_watchdog_ms_env("");
}

MU_TEST(task, watchdog_zero_disables_reporting) {
  // MUC_WATCHDOG_MS=0 turns stall reporting off (the monitor thread and its timer service
  // stay active).
  set_watchdog_ms_env("0");
  CHECK_EQ(init_single(), MUC_TASK_OK);
  volatile unsigned long long sink = 0;
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now() - start)
             .count() < 120) {
    for (int i = 0; i < 4096; ++i) sink += static_cast<unsigned long long>(i);
  }
  (void)sink;
  CHECK_EQ(muc_rt_watchdog_report_count(), size_t{0});
  muc_task_runtime_shutdown();
  set_watchdog_ms_env("");
}

namespace {

struct StackBoundsProbe {
  void* low = nullptr;
  void* high = nullptr;
  size_t remaining = 0;
};

void stack_bounds_probe_entry(void* argument) {
  auto* probe = static_cast<StackBoundsProbe*>(argument);
  (void)muc_task_current_stack_bounds(&probe->low, &probe->high);
  probe->remaining = muc_task_current_stack_remaining();
}

}  // namespace

MU_TEST(task, spawn_honours_requested_stack_bytes) {
  // A non-zero stack_bytes request selects the task stack size (64 KiB is a size class,
  // so the usable range is exactly the requested size); out-of-range requests are
  // rejected before any stack is allocated.
  CHECK_EQ(init_single(), MUC_TASK_OK);
  StackBoundsProbe probe;
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(stack_bounds_probe_entry, &probe, 64u * 1024u, &task), MUC_TASK_OK);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  CHECK(probe.low != nullptr);
  CHECK(probe.high != nullptr);
  CHECK_EQ(static_cast<size_t>(static_cast<char*>(probe.high) - static_cast<char*>(probe.low)),
           64u * 1024u);
  CHECK(probe.remaining > 0u);
  // The minimum size class (16 KiB) must pass the entry stack check; a 32 KiB-class
  // request is similarly usable.
  for (size_t requested : {16u * 1024u, 24u * 1024u}) {
    StackBoundsProbe small;
    MucTask* small_task = nullptr;
    CHECK_EQ(muc_task_spawn(stack_bounds_probe_entry, &small, requested, &small_task),
             MUC_TASK_OK);
    CHECK_EQ(muc_task_join(small_task, nullptr), MUC_TASK_OK);
    CHECK(small.low != nullptr);
    CHECK(small.high != nullptr);
    CHECK(small.remaining > 0u);
  }
  MucTask* rejected = nullptr;
  CHECK_EQ(muc_task_spawn(stack_bounds_probe_entry, &probe, 1024u, &rejected),
           MUC_TASK_ERR_STACK_SIZE);
  CHECK(rejected == nullptr);
  muc_task_runtime_shutdown();
}

namespace {

struct BacktraceProbe {
  std::atomic<int> entered{0};
  MucTaskSemaphore gate;
};

void backtrace_blocked_entry(void* argument) {
  auto* probe = static_cast<BacktraceProbe*>(argument);
  probe->entered.store(1);
  muc_task_semaphore_acquire(&probe->gate);
}

}  // namespace

MU_TEST(task, suspended_task_backtrace_has_frames) {
  CHECK_EQ(init_single(), MUC_TASK_OK);
  BacktraceProbe probe;
  muc_task_semaphore_init(&probe.gate, 0);
  MucTask* task = nullptr;
  CHECK_EQ(muc_task_spawn(backtrace_blocked_entry, &probe, 0, &task), MUC_TASK_OK);
  for (int i = 0; i < 100 && probe.entered.load() == 0; ++i) muc_task_yield();
  // The task is parked on the semaphore now: its saved stack must walk at least one frame.
  std::uintptr_t frames[16] = {};
  const size_t count = muc_task_suspended_backtrace(task, frames, 16);
  CHECK(count > 0u);
  if (count > 0u) CHECK(frames[0] != 0u);
  muc_task_semaphore_release(&probe.gate);
  CHECK_EQ(muc_task_join(task, nullptr), MUC_TASK_OK);
  muc_task_runtime_shutdown();
}