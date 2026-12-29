// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      public task/fiber runtime ABI (Phase 1 M:N cooperative scheduler)
// not:       platform context switch or stack allocator internals (see muc_task.c)
// pass:      runtime
// concept:   task runtime

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUC_TASK_RUNTIME_VERSION 11u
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
  // Dynamic class-drop function for `payload` (itable slot 1), invoked once when the
  // receiver of the transferred record releases it. Null for records created without one.
  void (*drop)(void*);
} MucTaskException;

// Runtime configuration. Zero fields select defaults:
//   carrier_count: hardware concurrency (main/root context counts as one carrier; the
//                  runtime starts carrier_count - 1 worker threads)
//   default_stack_bytes: MUC_TASK_DEFAULT_STACK_BYTES
typedef struct MucTaskConfig {
  size_t carrier_count;
  size_t default_stack_bytes;
} MucTaskConfig;

// Initializes the runtime on the calling (main) thread. Idempotent. `shutdown` requires
// that every spawned task has been joined and runs on the initializing thread.
MucTaskStatus muc_task_runtime_init(void);
MucTaskStatus muc_task_runtime_init_config(const MucTaskConfig* config);
void muc_task_runtime_shutdown(void);
int muc_task_runtime_is_initialized(void);

// Spawns a task onto the runnable queues. `stack_bytes == 0` selects the configured
// default stack size; non-zero sizes are rounded up to the platform page size and must be
// in [MUC_TASK_MIN_STACK_BYTES, MUC_TASK_MAX_STACK_BYTES]. The returned handle is owned by
// the caller and must be joined exactly once.
MucTaskStatus muc_task_spawn(MucTaskEntry entry, void* argument, size_t stack_bytes,
                             MucTask** out_task);

// Spawns a task that owns `argument` through `release(argument)`: the release callback is
// invoked once after the entry returns (used for capturing delegate environments).
MucTaskStatus muc_task_spawn_release(MucTaskEntry entry, void* argument,
                                     void (*release)(void*), size_t stack_bytes,
                                     MucTask** out_task);

// Growable list of spawned tasks for dynamic structured parallelism (`para for`).
typedef struct MucTaskList MucTaskList;
MucTaskStatus muc_task_list_create(MucTaskList** out_list);
MucTaskStatus muc_task_list_spawn(MucTaskList* list, MucTaskEntry entry, void* argument,
                                  void (*release)(void*), size_t stack_bytes);
// Joins every task (transferring the first boundary exception to `out_exception` when
// non-null) and releases the list.
MucTaskStatus muc_task_list_join(MucTaskList* list, MucTaskException* out_exception);

// Joins every task and returns all boundary exception records in spawn order (one-time
// ownership transfer, `out_count` entries; the array is freed by
// `muc_task_exceptions_free` after the caller releases each payload). Always releases the
// list handle. Used by `TaskGroup.join`.
MucTaskStatus muc_task_list_join_all(MucTaskList* list, MucTaskException** out_records,
                                     size_t* out_count);
void muc_task_exceptions_free(MucTaskException* records);

// Waits for `task` to finish and releases its stack and handle. On the main/root context
// the caller participates as a carrier while waiting; inside a task the calling task is
// parked and woken when `task` finishes. If `out_exception` is non-null, any boundary
// exception record is transferred to it (one-time ownership). Joining self is rejected.
MucTaskStatus muc_task_join(MucTask* task, MucTaskException* out_exception);

// Cooperative yield. On the main/root context outside join this runs one ready slice if
// available. In debug task-runtime builds, yielding while the current task or root context
// is inside a shared-class `lock{}` section terminates.
void muc_task_yield(void);

// Shared-class gate lock-section depth tracking. The gate runtime calls enter after
// acquiring a gate and leave when releasing it; debug scheduling points check the depth.
void muc_task_lock_enter(void);
void muc_task_lock_leave(void);
int muc_task_current_lock_depth(void);

MucTask* muc_task_current(void);
// Stable task identity: the main/root context has id 1; spawned tasks start at 2.
uint64_t muc_task_current_id(void);
// Execution carrier identity of the current task (0 outside a runtime worker).
uint64_t muc_task_current_carrier_id(void);

// Records the current task's uncaught boundary exception. Compiler-generated task thunks
// call this after catching an uncaught Exception at the task boundary. The payload
// reference is transferred to the join result; a second capture on the same task aborts.
void muc_task_set_exception(const void* type_descriptor, void* payload);

// Reports the current task's usable stack bounds. Returns 0 on the root/main context
// (whose OS stack is not managed by the fiber allocator).
int muc_task_current_stack_bounds(void** out_low, void** out_high);

// Bytes between the current stack pointer estimate and the task's lower stack limit.
// Returns 0 outside a managed task or when the estimate is below the limit.
size_t muc_task_current_stack_remaining(void);

// Captures up to `max_frames` return addresses from the saved stack of a suspended
// (blocked) task, innermost first. Returns the number of frames written; 0 when the task
// is null, not blocked, or has no saved context. Walks frame-pointer chains, so the
// runtime and generated code must keep frame pointers (muc builds do). The task must not
// resume while this runs (deadlock watchdog / tests). Addresses are raw: resolve them with
// addr2line/objdump on the executable or a debugger.
size_t muc_task_suspended_backtrace(const MucTask* task, uintptr_t* frames,
                                    size_t max_frames);

// Function-entry software stack check + cooperative preemption poll (compiler hook target,
// called from the MIR StackCheckStmt at every generated function entry). Returns 1 when
// the current task's stack is exhausted with no room left to grow: the generated code then
// branches to its fail block, which raises StackOverflowException. Returns 0 otherwise
// (including on OS-root stacks, whose overflow is caught by the guard-page fault handler).
int muc_task_stack_check(void);

// Cooperative preemption poll only (loop-backedge slow path; the entry check already ran
// and the frame does not grow inside a loop).
void muc_task_preempt_poll(void);

// Per-execution-context storage slot (task-local context; exposed via std.fiber
// `task_local`/`set_task_local`, 16 S16.5.R02). A spawned task starts with null and does
// not inherit the creator's slot; the root/main context has its own slot. Values follow
// the task across carrier migration. Writes made before the runtime is initialized are
// kept and migrate to the main root task's slot on init.
void* muc_task_local_get(void);
void muc_task_local_set(void* value);

// Pending-mode exception state for the current execution context (task-local; follows the
// task across carrier migration). Returns a pointer to the {ptr, i64, ptr, i64, i8} block
// (runtime-abi.md); codegen accesses its fields through this accessor instead of module TLS.
void* muc_task_exc_state(void);

// Address-keyed blocking wait/wake (16 S16.3.R02.12, runtime-abi.md §8.3).
// `address` must point to a 4-byte naturally aligned atomic word maintained by the
// caller with std.atomic. `wait32`:
//   - returns MUC_WAIT_INVALID when address is null/misaligned;
//   - `timeout_ns < 0` waits forever; `timeout_ns >= 0` is a relative timeout in
//     nanoseconds (0 checks once and returns MUC_WAIT_TIMEOUT without parking);
//   - returns immediately when the word does not equal `expected`;
//   - otherwise parks the current task (carrier keeps scheduling) or blocks a plain
//     OS thread until woken or the deadline passes (`MUC_WAIT_TIMEOUT`). Spurious
//     wake-ups are allowed: callers re-check the word.
// `wake32` wakes at most `count` waiters on the same address (`count < 0` = all,
// `count == 0` = no-op); it covers task waiters and OS-thread waiters. wait/wake are
// wake-up hints only: they do not establish happens-before; callers order the word with
// release/acquire.
// `wait_many` waits on several words at once: returns MUC_WAIT_OK with `*out_index` set
// to a woken word index, MUC_WAIT_TIMEOUT, or MUC_WAIT_CANCELED when `cancel_word`
// (optional 4-byte atomic word) reads non-zero. Cancelling callers store a non-zero
// value to `cancel_word` and call `muc_rt_wake32(cancel_word, -1)`.
typedef enum MucWaitStatus {
  MUC_WAIT_OK = 0,
  MUC_WAIT_TIMEOUT = 1,
  MUC_WAIT_INVALID = 2,
  MUC_WAIT_CANCELED = 3,
} MucWaitStatus;

typedef struct MucWaitWord {
  void* address;
  uint32_t expected;
} MucWaitWord;

MucWaitStatus muc_rt_wait32(void* address, uint32_t expected, int64_t timeout_ns);
void muc_rt_wake32(void* address, int32_t count);
MucWaitStatus muc_rt_wait_many(const MucWaitWord* words, size_t count, int64_t timeout_ns,
                               const uint32_t* cancel_word, size_t* out_index);

// Suspends the current context for at least `nanoseconds` (wait-primitive v2):
//   - carrier task (including the main root task): parks the task until the deadline so
//     carriers keep running other tasks;
//   - `std.thread` root task or plain OS thread: OS sleep.
// Negative or zero durations return immediately.
void muc_task_sleep_ns(int64_t nanoseconds);

// ---- Fiber task-handle support (stage B1) ----
// A carrier task waiting in wait32/wait_many also registers a link on its own cancel
// flag, so muc_task_cancel wakes those waits with MUC_WAIT_CANCELED.
// Cooperative cancel request (idempotent; no synchronous interruption).
void muc_task_cancel(MucTask* task);
// Non-blocking completion query (state DONE and switched out); handle stays owned.
int muc_task_is_finished(MucTask* task);
// Waitable completion word (stage B4): address of a 32-bit word that reads 0 while the
// task runs and becomes 1 once it has finished (state DONE and switched out), usable as
// a muc_rt_wait32/muc_rt_wait_many word with expected 0. The word lives in the task
// record: valid until the handle is joined or a detached record is released.
const uint32_t* muc_task_finish_word(MucTask* task);
// Detach the handle: the task keeps running; the runtime releases its record, stack and
// boundary exception at completion (or immediately when already finished). The handle
// must not be used afterwards.
void muc_task_detach(MucTask* task);

// ---- I/O reactor core (stage A6) ----
// A runtime-owned reactor thread multiplexes OS completion/readiness events (Windows: an
// IOCP completion port; Linux: an epoll loop with an eventfd wake-up) and resumes tasks
// parked in `muc_rt_io_wait` through the same wait-node/timer machinery as wait32.
//
// `muc_rt_io_wait(key, timeout_ns)` parks the current task until a completion for `key`
// is delivered, the relative timeout expires (MUC_WAIT_TIMEOUT), or returns
// MUC_WAIT_INVALID for key 0 / when the reactor cannot start. All waiters on the same
// key are woken by one completion. `muc_rt_io_complete(key)` delivers a completion for
// `key` from any thread; like wake32 it carries no happens-before (publish data with
// release/acquire). `muc_rt_io_watch_fd` is the Linux epoll readiness adapter (one-shot
// EPOLLIN watch: when readable the reactor removes the watch and delivers `key`; the
// watch key must fit in 32 bits); on Windows it reports MUC_TASK_ERR_INVALID_ARGUMENT.
// On Windows the counterpart is the overlapped submission adapter
// (`muc_rt_io_register_handle` / `muc_rt_io_submit` below).
//
// Completion details (build 925): a completion may carry a byte count, a Win32 error
// code and an OVERLAPPED pointer. `muc_rt_io_wait_ex(key, timeout_ns, out)` behaves like
// `muc_rt_io_wait` and copies the details into `*out` when it reports MUC_WAIT_OK
// (`out` may be NULL; the struct is zeroed on entry).
MucWaitStatus muc_rt_io_wait(uint64_t key, int64_t timeout_ns);
void muc_rt_io_complete(uint64_t key);
MucTaskStatus muc_rt_io_watch_fd(int fd, uint64_t key);

// Completion details delivered with MUC_WAIT_OK by `muc_rt_io_wait_ex`:
//   `bytes`      - byte count of the completion packet (0 for muc_rt_io_complete);
//   `error`      - Win32 error code for a failed or cancelled overlapped operation
//                  (ERROR_OPERATION_ABORTED when cancelled via CancelIoEx); 0 = success;
//   `overlapped` - OVERLAPPED pointer carried by the packet (NULL for post-only completes).
typedef struct MucIoCompletion {
  uint64_t bytes;
  uint32_t error;
  uint32_t reserved;
  void* overlapped;
} MucIoCompletion;

MucWaitStatus muc_rt_io_wait_ex(uint64_t key, int64_t timeout_ns, MucIoCompletion* out);

// Windows overlapped I/O submission adapter (build 925, the counterpart of the Linux
// `muc_rt_io_watch_fd` readiness watch):
//   - `muc_rt_io_register_handle(handle, key)` associates a file/socket/pipe handle with
//     the runtime IOCP under completion key `key` (CreateIoCompletionPort). Overlapped
//     operations issued on the handle with an OVERLAPPED complete on the reactor: success,
//     error and cancellation completions all wake waiters of `key` via
//     `muc_rt_io_wait_ex` with their details (the error code comes from
//     GetLastError() of the failed dequeue). Returns MUC_TASK_ERR_INVALID_ARGUMENT for a
//     null handle, key 0 or when the reactor cannot start.
//   - `muc_rt_io_submit(key, overlapped, bytes)` posts a completion packet carrying
//     `overlapped` and `bytes` for `key` (PostQueuedCompletionStatus): waiters of `key`
//     wake as with `muc_rt_io_complete` and see the details in MucIoCompletion.
// On Linux both return MUC_TASK_ERR_INVALID_ARGUMENT (use `muc_rt_io_watch_fd` /
// `muc_rt_io_complete` there).
MucTaskStatus muc_rt_io_register_handle(void* handle, uint64_t key);
MucTaskStatus muc_rt_io_submit(uint64_t key, void* overlapped, uint64_t bytes);

// ---- Blocking offload pool (stage A5) ----
// Runs `entry(argument)` on a runtime-owned pool of OS threads (each hosts a root task, so
// blocking calls and wait primitives work inside). The pool grows on demand up to a cap
// (default 64 threads; MUC_BLOCKING_THREADS overrides). On success the runtime owns
// `argument` and calls `release(argument)` once after `entry` returns. Intended for
// blocking FFI / OS calls that would otherwise stall a carrier task.
typedef void (*MucBlockingEntry)(void* argument);
MucTaskStatus muc_task_blocking_spawn(MucBlockingEntry entry, void* argument,
                                      void (*release)(void*));

// ---- Blocking job handles (stage B3, Fiber<T> blocking offload) ----
// Like muc_task_blocking_spawn but returns an opaque job handle (NULL on failure):
//   muc_task_blocking_join waits for completion (parks carrier tasks) and transfers any
//   captured boundary exception record, then frees the job; muc_task_blocking_is_finished
//   polls completion; muc_task_blocking_detach releases the job when it finishes (or now
//   when already finished).
void* muc_task_blocking_spawn_handle(MucBlockingEntry entry, void* argument,
                                     void (*release)(void*));
MucTaskStatus muc_task_blocking_join(void* job, MucTaskException* out_exception);
int muc_task_blocking_is_finished(void* job);
void muc_task_blocking_detach(void* job);
// Blocking job counterpart of muc_task_finish_word (0 while running, 1 once done);
// valid until the job is joined or detached.
const uint32_t* muc_task_blocking_finish_word(void* job);

// OS threads for `std.thread` (build 898): each spawned thread hosts its own root task
// (a real MucTask pinned to the thread, not scheduled on the carrier pool) so the body may
// use `para`/TaskGroup and the blocking wait primitives. The runtime takes ownership of
// `argument` on success and calls `release(argument)` once after the entry returns (the
// compiler's delegate environment release hook). On failure NULL is returned and the caller
// still owns `argument`.
typedef void (*MucThreadEntry)(void* argument);
void* muc_rt_thread_spawn(MucThreadEntry entry, void* argument, void (*release)(void*));

// Waits for the OS thread to finish and releases its handle. Any boundary exception record
// is transferred once through `out_type`/`out_payload` (caller owns the payload reference).
MucTaskStatus muc_rt_thread_join(void* handle, const void** out_type, void** out_payload,
                                 void (**out_drop)(void*));
int muc_rt_thread_is_finished(void* handle);
uint64_t muc_rt_thread_current_id(void);

// ---- std.thread options / handle support (stage B2) ----
// Sets the options for the calling thread's next muc_rt_thread_spawn call (consumed by
// that call): `name` (UTF-8, copied; may be NULL/0) is applied to the spawned OS thread
// (Windows SetThreadDescription / Linux PR_SET_NAME) and `stack_size` (0 = OS default)
// is passed to thread creation.
void muc_rt_thread_set_spawn_options(const char* name, size_t name_len, size_t stack_size);
// Detaches an OS-thread handle: the thread keeps running; the runtime releases its
// record when it exits (or immediately when already finished). Handle must not be used
// afterwards.
void muc_rt_thread_detach(void* handle);
// OS thread id of a spawned thread (0 until the thread has started).
uint64_t muc_rt_thread_id_of(void* handle);

// Host usable hardware concurrency (clamped to [1, MUC_TASK_CPUS_MAX]); used by library
// containers that derive a default shard count from the host without exposing runtime config.
size_t muc_rt_hardware_concurrency(void);

// ---- Runtime monitor diagnostics (build 934/935) ----
// The runtime starts one low-frequency monitor thread at initialization (MUC_MONITOR=off
// disables it): it advances expired deadline timers at the earliest armed deadline and
// runs two watchdogs.
//   - carrier watchdog: reports a carrier that stays inside one task for longer than
//     MUC_WATCHDOG_MS (default 1000; 0 disables reporting; the timer service stays) to
//     stderr once per stall episode: a blocking call on a carrier, non-preemptible code
//     or a long lock section.
//   - deadlock watchdog: when every task is blocked and no timer, reactor waiter, blocking
//     pool job or user std.thread root could wake one for MUC_DEADLOCK_MS (default 1000;
//     0 disables), prints a deadlock diagnostic to stderr and aborts.
// Returns the number of carrier watchdog diagnostics emitted since initialization (0
// after shutdown; always 0 when the watchdog/monitor is disabled).
size_t muc_rt_watchdog_report_count(void);

// Aborts the process for unjoined handles (TaskGroup/JoinHandle destructors).
void muc_rt_task_terminate(void);

// Releases one transferred boundary-exception payload through its dynamic class drop
// function (stored in the record). Null payload or drop is a no-op.
void muc_rt_exception_release(void* payload, void* drop);
void muc_task_set_exception_drop(const void* type_descriptor, void* payload,
                                 void (*drop)(void*));

#ifdef __cplusplus
}
#endif
