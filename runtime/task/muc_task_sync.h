// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      task-aware blocking synchronization primitives (Phase 1 runtime backing)
// not:       public Mulan std.sync types or guards (compiler/library layer)
// pass:      runtime
// concept:   task-aware synchronization

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct MucTask;

typedef struct MucTaskMutex {
  uint64_t owner;  // task id of the holder; 0 = unlocked
  uint32_t locked;
  uint32_t reserved;
  struct MucTask* waiters;
} MucTaskMutex;

typedef struct MucTaskCondvar {
  struct MucTask* waiters;
} MucTaskCondvar;

typedef struct MucTaskSemaphore {
  int64_t count;
  struct MucTask* waiters;
} MucTaskSemaphore;

typedef struct MucTaskBarrier {
  size_t parties;
  size_t arrived;
  uint64_t generation;
  struct MucTask* waiters;
} MucTaskBarrier;

typedef struct MucTaskOnce {
  int state;  // 0 = uninitialized, 1 = running, 2 = done
  struct MucTask* waiters;
} MucTaskOnce;

typedef struct MucTaskRwLock {
  uint64_t writer;  // task id when write-locked; 0 otherwise
  uint32_t writer_active;
  uint32_t readers;
  size_t writers_waiting;
  struct MucTask* waiters;
} MucTaskRwLock;

// A blocking operation parks the current task and lets its carrier run other ready tasks.
// Primitives are task-aware and must be initialized before use; the scheduler owns all
// internal state (no separate OS mutex per object). Mutex/RwLock are non-recursive.

void muc_task_mutex_init(MucTaskMutex* mutex);
void muc_task_mutex_lock(MucTaskMutex* mutex);
int muc_task_mutex_try_lock(MucTaskMutex* mutex);  // 1 = acquired, 0 = busy
void muc_task_mutex_unlock(MucTaskMutex* mutex);

void muc_task_condvar_init(MucTaskCondvar* condvar);
// Waits on `condvar`, atomically releasing and reacquiring `mutex` (must be held by the
// current task).
void muc_task_condvar_wait(MucTaskCondvar* condvar, MucTaskMutex* mutex);
void muc_task_condvar_signal(MucTaskCondvar* condvar);
void muc_task_condvar_broadcast(MucTaskCondvar* condvar);

void muc_task_semaphore_init(MucTaskSemaphore* semaphore, int64_t initial_count);
void muc_task_semaphore_acquire(MucTaskSemaphore* semaphore);
int muc_task_semaphore_try_acquire(MucTaskSemaphore* semaphore);  // 1 = acquired
void muc_task_semaphore_release(MucTaskSemaphore* semaphore);

void muc_task_barrier_init(MucTaskBarrier* barrier, size_t parties);
void muc_task_barrier_wait(MucTaskBarrier* barrier);

void muc_task_once_init(MucTaskOnce* once);
void muc_task_once_call(MucTaskOnce* once, void (*function)(void*), void* argument);

void muc_task_rwlock_init(MucTaskRwLock* lock);
void muc_task_rwlock_read_lock(MucTaskRwLock* lock);
int muc_task_rwlock_try_read_lock(MucTaskRwLock* lock);  // 1 = acquired
void muc_task_rwlock_read_unlock(MucTaskRwLock* lock);
void muc_task_rwlock_write_lock(MucTaskRwLock* lock);
int muc_task_rwlock_try_write_lock(MucTaskRwLock* lock);  // 1 = acquired
void muc_task_rwlock_write_unlock(MucTaskRwLock* lock);

#ifdef __cplusplus
}
#endif
