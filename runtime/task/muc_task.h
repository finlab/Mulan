// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      public task/fiber runtime ABI (Phase 0 single-carrier skeleton)
// not:       platform context switch or stack allocator internals (see muc_task.c)
// pass:      runtime
// concept:   task runtime

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUC_TASK_RUNTIME_VERSION 1u
#define MUC_TASK_DEFAULT_STACK_BYTES (256u * 1024u)
#define MUC_TASK_MIN_STACK_BYTES (16u * 1024u)
#define MUC_TASK_MAX_STACK_BYTES (1024u * 1024u * 1024u)
#define MUC_TASK_STACK_ALIGNMENT 16u

typedef enum MucTaskStatus {
  MUC_TASK_OK = 0,
  MUC_TASK_ERR_INVALID_ARGUMENT = 1,
  MUC_TASK_ERR_OUT_OF_MEMORY = 2,
  MUC_TASK_ERR_STACK_SIZE = 3,
  MUC_TASK_ERR_DEADLOCK = 4,
  MUC_TASK_ERR_BUSY = 5,
  MUC_TASK_ERR_STACK_OVERFLOW = 6,
} MucTaskStatus;

typedef struct MucTask MucTask;
typedef void (*MucTaskEntry)(void* argument);

// One-time ownership transfer at a task boundary (decision 108 / 14 S14.6.R01.8).
// `payload` is a Mulan class handle; the runtime only stores the transfer, not the RC.
typedef struct MucTaskException {
  const void* type_descriptor;
  void* payload;
} MucTaskException;

// Initializes the runtime on the calling carrier. Idempotent. `shutdown` requires that
// every spawned task has been joined.
MucTaskStatus muc_task_runtime_init(void);
void muc_task_runtime_shutdown(void);
int muc_task_runtime_is_initialized(void);

// Spawns a task onto the runnable queue. `stack_bytes == 0` selects the default stack
// size; non-zero sizes are rounded up to the platform page size and must be in
// [MUC_TASK_MIN_STACK_BYTES, MUC_TASK_MAX_STACK_BYTES]. The returned handle is owned by
// the caller and must be joined exactly once.
MucTaskStatus muc_task_spawn(MucTaskEntry entry, void* argument, size_t stack_bytes,
                             MucTask** out_task);

// Waits for `task` to finish and releases its stack and handle. If `out_exception` is
// non-null, any boundary exception record is transferred to it (one-time ownership).
// Calling join on a task from itself is rejected.
MucTaskStatus muc_task_join(MucTask* task, MucTaskException* out_exception);

// Cooperative yield on the current carrier's task. No-op on the root/main execution
// context when no other task is ready.
void muc_task_yield(void);

MucTask* muc_task_current(void);
// Stable task identity: the main/root context has id 1; spawned tasks start at 2.
uint64_t muc_task_current_id(void);

// Records the current task's uncaught boundary exception. Compiler-generated task thunks
// call this after catching uncaught Error/Exception at the task boundary. The payload
// reference is transferred to the join result; a second capture on the same task aborts.
void muc_task_set_exception(const void* type_descriptor, void* payload);

// Reports the current task's usable stack bounds. Returns 0 on the root/main context
// (whose OS stack is not managed by the fiber allocator).
int muc_task_current_stack_bounds(void** out_low, void** out_high);

// Bytes between the current stack pointer estimate and the task's lower stack limit.
// Returns 0 outside a managed task or when the estimate is below the limit.
size_t muc_task_current_stack_remaining(void);

// Function-entry software stack check (compiler hook target in later phases). If the
// current stack pointer is within the reserved margin of the lower stack limit, reports a
// stack-overflow diagnostic and terminates the process.
void muc_task_stack_check(void);

#ifdef __cplusplus
}
#endif
