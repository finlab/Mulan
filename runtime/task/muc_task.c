// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

// owns:      task runtime Phase 1: M:N cooperative carriers, stacks, trampoline
// not:       platform context switch assembly (muc_context_x86_64.S / muc_context_aarch64.S)
// pass:      runtime
// concept:   task runtime

#include "muc_task.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "muc_context.h"
#include "muc_task_sync.h"

#if defined(_WIN32)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/futex.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <sys/event.h>
#endif
#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

#define MUC_TASK_CPUS_MAX 256u
#define MUC_TASK_STACK_GUARD_PAGES 1u
#define MUC_TASK_STACK_CHECK_MARGIN_BYTES (32u * 1024u)
// Dispatcher stack for carrier 0: the main thread's own stack executes the root task,
// so the carrier-0 scheduler loop needs a separate stack to switch onto.
#define MUC_TASK_DISPATCH_STACK_BYTES (64u * 1024u)

// Stack pool (stage A2): per-carrier cache keyed by power-of-two size classes
// (16 KiB .. 1 MiB). Stacks are reserved in full virtual address space but committed
// lazily from the top in chunks as the task's stack pointer approaches the committed low.
#define MUC_STACK_CLASS_MIN_BYTES (16u * 1024u)
#define MUC_STACK_CLASS_COUNT 7u
#define MUC_STACK_POOL_PER_CLASS 8u
#define MUC_STACK_INITIAL_COMMIT_BYTES (64u * 1024u)
#define MUC_STACK_GROW_CHUNK_BYTES (64u * 1024u)

_Static_assert(offsetof(MucContext, sp) == 0, "context layout is read by assembly");
_Static_assert(offsetof(MucContext, stack_base) == sizeof(void*),
               "context layout is read by assembly");
_Static_assert(offsetof(MucContext, stack_limit) == 2 * sizeof(void*),
               "context layout is read by assembly");
_Static_assert(offsetof(MucContext, deallocation) == 3 * sizeof(void*),
               "context layout is read by assembly");

typedef struct MucStack {
  void* reserve_base;
  size_t reserve_size;
  void* stack_high;  // high end of usable stack
  void* stack_low;   // low end of usable stack (above the guard page)
  void* commit_low;  // lowest committed address in [stack_low, stack_high]
  size_t usable_bytes;
  size_t page_size;
  int pool_class;  // size-class index when eligible for the per-carrier cache, else -1
} MucStack;

typedef struct MucStackPoolEntry {
  struct MucStackPoolEntry* next;
  MucStack stack;
} MucStackPoolEntry;

typedef enum MucTaskState {
  MUC_TASK_READY = 0,
  MUC_TASK_RUNNING,
  MUC_TASK_BLOCKED,
  MUC_TASK_DONE,
} MucTaskState;

typedef struct MucCarrier MucCarrier;
typedef struct MucTimer MucTimer;
typedef struct MucWaitLink MucWaitLink;

#if defined(_WIN32)
typedef CRITICAL_SECTION MucMutex;
typedef CONDITION_VARIABLE MucCond;
typedef HANDLE MucThread;
#else
typedef pthread_mutex_t MucMutex;
typedef pthread_cond_t MucCond;
typedef pthread_t MucThread;
#endif

// Pending-mode exception state block (runtime-abi.md). Layout is shared with codegen's
// `muc.exc_state` struct and the accessor `muc_task_exc_state`: `{ptr, i64, ptr, i64, i8}`.
typedef struct MucExcState {
  void* value;
  uint64_t tag;
  void* message;
  uint64_t message_len;
  uint8_t pending;
} MucExcState;

_Static_assert(sizeof(MucExcState) == 40, "MucExcState layout is part of the codegen ABI");
_Static_assert(offsetof(MucExcState, value) == 0, "MucExcState.value offset");
_Static_assert(offsetof(MucExcState, tag) == 8, "MucExcState.tag offset");
_Static_assert(offsetof(MucExcState, message) == 16, "MucExcState.message offset");
_Static_assert(offsetof(MucExcState, message_len) == 24, "MucExcState.message_len offset");
_Static_assert(offsetof(MucExcState, pending) == 32, "MucExcState.pending offset");

struct MucTask {
  MucContext context;
  MucStack stack;
  MucTaskEntry entry;
  void* argument;
  void (*argument_release)(void*);
  uint64_t id;
  MucTaskState state;
  MucCarrier* running_on;  // carrier currently executing (or switching out) this task
  MucTask* ready_next;
  MucTask* ready_prev;
  MucTask* wait_next;  // intrusive link in a wait queue (join/sync)
  MucTask* live_next;  // intrusive list of live carrier tasks (deadlock diagnostics)
  MucTask* live_prev;
  MucTask* waiters;    // tasks blocked in join on this task
  int exception_present;
  const void* exception_type;
  void* exception_payload;
  void (*exception_drop)(void*);
  int lock_depth;
  void* local;
  uint64_t slice_start_ns;  // preemption poll: start of the current time slice (0 = unset)
  uint32_t poll_ticks;      // preemption poll: safepoint checks since the last clock sample
  uint32_t cancel_flag;     // cooperative cancel request (muc_task_cancel)
  uint32_t finish_word;     // 0 while running, 1 once finished (B4 waitable finish word)
  int detached;             // handle detached: free the record at completion
  int thread_root;            // 1 for an OS-thread root task (never carrier-scheduled)
  MucCond* thread_wait_cond;  // non-null while a thread-root task blocks on a wait list
  MucExcState exc;            // pending-mode exception state (task-local, follows migration)
  int stack_overflow_suppressed;  // overflow already raised; let the handler unwind within the margin
};

typedef struct MucTaskQueue {
  MucTask* head;
  MucTask* tail;
  size_t count;
} MucTaskQueue;

struct MucCarrier {
  size_t index;
  MucContext root_context;
  MucTaskQueue queue;
  int sleeping;
  int in_idle_list;
  MucCarrier* idle_next;  // intrusive list of sleeping carriers waiting for work
  MucCond cond;           // per-carrier wake-up condition variable (scheduler lock held)
  int thread_started;
  MucThread thread;
  // Watchdog bookkeeping (scheduler lock): the task currently dispatched on this carrier
  // and its dispatch time; `stall_reported` debounces one diagnostic per stall episode.
  MucTask* current_task;
  uint64_t dispatch_ns;
  int stall_reported;
  MucStackPoolEntry* stack_pool[MUC_STACK_CLASS_COUNT];
  size_t stack_pool_count[MUC_STACK_CLASS_COUNT];
};

typedef struct MucRuntime {
  int initialized;
  int shutting_down;
  // Runtime locks. Fixed acquisition order (outermost -> innermost):
  //   wait_lock -> timer_lock -> lock (scheduler)
  // wait_lock protects the address wait table, the wait-node/link state and the reactor
  // wait lists; timer_lock protects the deadline timer queue; lock protects the ready
  // queues, carrier sleep/idle state, task state, counters and task-side sync wait lists.
  // Never acquire a lock earlier in the chain while holding a later one.
  MucMutex lock;
  MucMutex wait_lock;
  MucMutex timer_lock;
  MucCarrier* carriers;
  size_t carrier_count;
  MucCarrier* idle_carriers;  // sleeping carriers (woken one at a time on new work)
  MucWaitLink** wait_buckets;
  MucWaitLink** wait_bucket_tails;
  size_t wait_bucket_mask;
  MucTaskQueue global_queue;
  uint64_t next_task_id;
  uint64_t root_task_id;
  size_t default_stack_bytes;
  size_t live_tasks;
  MucTask* live_task_list;  // live carrier tasks (blocked-task stack traces)
  size_t running_tasks;
  uint64_t preempt_quantum_ns;  // cooperative safepoint preemption time slice (0 = off)
  uint64_t activity_epoch;      // bumped on every dispatch/wake/enqueue (deadlock watchdog)
  size_t thread_roots_live;     // live user std.thread roots (blocking-pool workers excluded)
  int root_lock_depth;
  void* root_local;
  MucTimer* timers;  // armed deadline timers sorted by ascending deadline
  // Main thread root task (id 1): runs on the main OS stack, pinned to carrier 0.
  MucTask root_task;
  MucStack root_dispatch_stack;
#if defined(_WIN32)
  PVOID stack_guard_handler;
#endif
} MucRuntime;

static MucRuntime g_runtime;
static _Thread_local MucTask* volatile tls_current = NULL;
// Pending exception state for contexts without a task record: before runtime init and on
// foreign OS threads that never entered the runtime. Migrated to the main root task at init.
static _Thread_local MucExcState tls_exc_fallback;

static int stack_commit_range(void* low, size_t bytes);

// Intrusive list of live carrier tasks, maintained under the scheduler lock, used by the
// deadlock watchdog to print the saved stack of each blocked task. Thread-root tasks
// (std.thread / blocking workers) are not linked; the deadlock snapshot has none live.
static void live_task_link_locked(MucTask* task) {
  task->live_prev = NULL;
  task->live_next = g_runtime.live_task_list;
  if (g_runtime.live_task_list != NULL) g_runtime.live_task_list->live_prev = task;
  g_runtime.live_task_list = task;
}

static void live_task_unlink_locked(MucTask* task) {
  if (task->live_prev != NULL) {
    task->live_prev->live_next = task->live_next;
  } else if (g_runtime.live_task_list == task) {
    g_runtime.live_task_list = task->live_next;
  }
  if (task->live_next != NULL) task->live_next->live_prev = task->live_prev;
  task->live_prev = NULL;
  task->live_next = NULL;
}

#if defined(_WIN32)
static LONG CALLBACK task_stack_guard_handler(PEXCEPTION_POINTERS info) {
  if (!g_runtime.initialized || info == NULL || info->ExceptionRecord == NULL ||
      tls_current == NULL) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const DWORD code = info->ExceptionRecord->ExceptionCode;
  bool stack_guard = code == EXCEPTION_STACK_OVERFLOW;
  if (code == EXCEPTION_ACCESS_VIOLATION &&
      info->ExceptionRecord->NumberParameters >= 2) {
    const uintptr_t address =
        (uintptr_t)info->ExceptionRecord->ExceptionInformation[1];
    MucStack* stack = &tls_current->stack;
    // Demand-commit: a fault in the reserved-but-uncommitted part of a task stack
    // commits the faulting page(s) and resumes, but only when the faulting stack has
    // at least one page of committed headroom above the fault page for exception
    // dispatch; otherwise the stack is treated as overflowed.
    if (stack->reserve_base != NULL && stack->stack_low != NULL &&
        stack->commit_low != NULL && address >= (uintptr_t)stack->stack_low &&
        address < (uintptr_t)stack->commit_low) {
      const size_t page = stack->page_size != 0 ? stack->page_size : 4096u;
      const uintptr_t fault_page = address & ~(uintptr_t)(page - 1u);
      const uintptr_t rsp = info->ContextRecord != NULL
                                ? (uintptr_t)info->ContextRecord->Rsp
                                : 0;
      if (rsp >= fault_page + page &&
          stack_commit_range((void*)fault_page,
                             (uintptr_t)stack->commit_low - fault_page)) {
        stack->commit_low = (void*)fault_page;
        return EXCEPTION_CONTINUE_EXECUTION;
      }
      stack_guard = true;  // no headroom to grow: report a stack overflow
    }
    if (stack->reserve_base != NULL && stack->stack_low != NULL &&
        address >= (uintptr_t)stack->reserve_base &&
        address < (uintptr_t)stack->stack_low) {
      stack_guard = true;
    }
  }
  if (!stack_guard) return EXCEPTION_CONTINUE_SEARCH;
  fprintf(stderr, "muc: task stack overflow (task %llu)\n",
          (unsigned long long)tls_current->id);
  fflush(stderr);
  abort();
}
#endif

// One OS thread spawned by `std.thread`. The embedded root task is a real `MucTask` on this
// thread's OS stack: it is visible through `muc_task_current*` and owns the thread's boundary
// exception/lock/local state, but it is never enqueued on the carrier pool.
typedef struct MucOsThread {
  MucThread thread;
  MucTask root_task;
  MucTaskEntry entry;
  void* argument;
  void (*argument_release)(void*);
  uint32_t finished;      // atomic; also the wait32 word for join
  uint32_t detached;      // atomic: handle detached by muc_rt_thread_detach
  uint64_t os_thread_id;  // atomic: ThreadId of the hosted OS thread (0 until started)
  char* name;             // owned UTF-8 thread name copy, or NULL
  size_t name_len;
  size_t stack_size;      // requested stack size (0 = OS default)
} MucOsThread;

// Defined with the blocking offload pool below. Pool workers are spawned through
// muc_rt_thread_spawn but are not user std.thread roots; the deadlock watchdog must not
// treat an idle pool worker as a wake source.
static void blocking_worker_main(void* argument);

// Pending spawn options for the calling thread's next muc_rt_thread_spawn call.
static _Thread_local struct {
  char* name;
  size_t name_len;
  size_t stack_size;
} tls_thread_spawn_options;

void muc_rt_thread_set_spawn_options(const char* name, size_t name_len, size_t stack_size) {
  free(tls_thread_spawn_options.name);
  tls_thread_spawn_options.name = NULL;
  tls_thread_spawn_options.name_len = 0;
  tls_thread_spawn_options.stack_size = stack_size;
  if (name != NULL && name_len > 0) {
    char* copy = (char*)malloc(name_len + 1);
    if (copy != NULL) {
      memcpy(copy, name, name_len);
      copy[name_len] = '\0';
      tls_thread_spawn_options.name = copy;
      tls_thread_spawn_options.name_len = name_len;
    }
  }
}

// Address-keyed wait table for `muc_rt_wait32` / `muc_rt_wake32` / `muc_rt_wait_many`.
// A waiter node registers one link per waited word. Links live on the waiting task's
// fiber stack (stable across suspension) or on the waiting OS thread's stack; wake and
// timer expiry unlink them before the waiter returns. All table state and the wait-node
// state are protected by g_runtime.wait_lock; the timer queue has its own timer_lock.
#define MUC_WAIT_BUCKETS 64u

typedef struct MucWaitNode MucWaitNode;

struct MucWaitLink {
  struct MucWaitLink* next;
  struct MucWaitLink* prev;
  void* address;   // exact wait word (buckets may hold several addresses)
  MucWaitNode* owner;
  size_t index;    // index of the waited word
  int linked;      // 1 while linked in a bucket
  int cancel_link; // 1 for the optional cancel-word slot
};

// Deadline timer used by timed waits and sleeps. Timers live on the waiter's stack; the
// queue (g_runtime.timers) holds armed timers sorted by ascending deadline and is
// protected by g_runtime.timer_lock (wait-node timers are armed/disarmed under
// wait_lock, with timer_lock taken nested for the list mutation).
struct MucTimer {
  struct MucTimer* next;
  struct MucTimer* prev;
  uint64_t deadline_ns;  // monotonic
  MucWaitNode* owner;    // timed wait node to wake, or NULL for a bare sleep
  MucTask* sleep_task;   // bare sleep target
  int armed;
};

struct MucWaitNode {
  MucTask* task;       // non-NULL for a carrier task waiter, NULL for an OS-thread waiter
  int woken;           // 0 while waiting; set by wake, cancel or timer expiry
  int status;          // MUC_WAIT_* reported to the waiter
  size_t woken_index;  // word index (or cancel slot) that woke the waiter
  MucWaitLink* links;  // array of link_count stack-local links
  size_t link_count;
  MucTimer timer;      // deadline timer (carrier task waiters only)
  uint32_t futex_word; // OS-thread waiter futex word (incremented by the waker)
};

// Wait-table bucket count is chosen at runtime init from the carrier count
// (power of two, 64..1024); arrays live in g_runtime and are protected by
// g_runtime.wait_lock.

// Releases one boundary exception record's payload outside the scheduler lock. The drop
// hook is the dynamic class drop function captured at the task boundary.
static void release_exception_record(void* payload, void (*drop)(void*)) {
  if (payload == NULL || drop == NULL) return;
  drop(payload);
}

static void wait_bucket_append_locked(unsigned bucket, MucWaitLink* link) {
  link->next = NULL;
  link->prev = g_runtime.wait_bucket_tails[bucket];
  if (link->prev != NULL) {
    link->prev->next = link;
  } else {
    g_runtime.wait_buckets[bucket] = link;
  }
  g_runtime.wait_bucket_tails[bucket] = link;
  link->linked = 1;
}

static unsigned wait_bucket_index(void* address) {
  return (unsigned)((((uintptr_t)address) >> 2) & g_runtime.wait_bucket_mask);
}

static void wait_link_remove_locked(MucWaitLink* link) {
  if (!link->linked) return;
  const unsigned bucket = wait_bucket_index(link->address);
  if (link->prev != NULL) {
    link->prev->next = link->next;
  } else {
    g_runtime.wait_buckets[bucket] = link->next;
  }
  if (link->next != NULL) {
    link->next->prev = link->prev;
  } else {
    g_runtime.wait_bucket_tails[bucket] = link->prev;
  }
  link->next = NULL;
  link->prev = NULL;
  link->linked = 0;
}

// A task may resume on a different carrier thread after a context switch; volatile keeps
// the compiler from caching these thread-local values across a switch.
static _Thread_local MucCarrier* volatile tls_carrier = NULL;
static _Thread_local int tls_is_main_thread = 0;

#if defined(__GNUC__) || defined(__clang__)
#define MUC_NOINLINE __attribute__((noinline))
#else
#define MUC_NOINLINE
#endif
// A task may resume on another carrier thread after any context switch. Compiler TLS
// access can cache the thread's TLS block address across calls in one function, so every
// read goes through a fresh non-inlined call instead of touching the `_Thread_local`
// variable directly from code that may survive a switch.
static MUC_NOINLINE MucTask* current_task_tls(void) { return tls_current; }
static MUC_NOINLINE MucCarrier* current_carrier_tls(void) { return tls_carrier; }
static MUC_NOINLINE int is_main_thread_tls(void) { return tls_is_main_thread; }

#if defined(_WIN32)
static int mutex_init(MucMutex* mutex) {
  InitializeCriticalSection(mutex);
  return 1;
}
static void mutex_destroy(MucMutex* mutex) { DeleteCriticalSection(mutex); }
static void mutex_lock(MucMutex* mutex) { EnterCriticalSection(mutex); }
static void mutex_unlock(MucMutex* mutex) { LeaveCriticalSection(mutex); }
static int cond_init(MucCond* cond) {
  InitializeConditionVariable(cond);
  return 1;
}
static void cond_destroy(MucCond* cond) { (void)cond; }
static void cond_wait(MucCond* cond, MucMutex* mutex) {
  (void)SleepConditionVariableCS(cond, mutex, INFINITE);
}
static void cond_broadcast(MucCond* cond) { WakeAllConditionVariable(cond); }
static void cond_signal(MucCond* cond) { WakeConditionVariable(cond); }
#else
static int mutex_init(MucMutex* mutex) {
  return pthread_mutex_init(mutex, NULL) == 0;
}
static void mutex_destroy(MucMutex* mutex) { pthread_mutex_destroy(mutex); }
static void mutex_lock(MucMutex* mutex) { pthread_mutex_lock(mutex); }
static void mutex_unlock(MucMutex* mutex) { pthread_mutex_unlock(mutex); }
static int cond_init(MucCond* cond) { return pthread_cond_init(cond, NULL) == 0; }
static void cond_destroy(MucCond* cond) { pthread_cond_destroy(cond); }
static void cond_wait(MucCond* cond, MucMutex* mutex) {
  pthread_cond_wait(cond, mutex);
}
static void cond_broadcast(MucCond* cond) { pthread_cond_broadcast(cond); }
static void cond_signal(MucCond* cond) { pthread_cond_signal(cond); }
#endif

// Monotonic nanosecond clock for deadline timers and sleep. Not an ABI surface: the
// runtime only compares its own readings.
static uint64_t monotonic_now_ns(void) {
#if defined(_WIN32)
  static volatile LONG64 g_qpc_frequency = 0;
  if (g_qpc_frequency == 0) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    InterlockedCompareExchange64(&g_qpc_frequency, frequency.QuadPart, 0);
  }
  LARGE_INTEGER counter;
  QueryPerformanceCounter(&counter);
  const uint64_t ticks = (uint64_t)counter.QuadPart;
  const uint64_t frequency = (uint64_t)g_qpc_frequency;
  // Split whole seconds and remainder before scaling so the multiply cannot overflow.
  return (ticks / frequency) * 1000000000ull +
         ((ticks % frequency) * 1000000000ull) / frequency;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

// Waits on `cond` (runtime lock held) until woken or `deadline_ns` (monotonic) passes.
// Returns 1 when the deadline passed without a wake, 0 when woken.
static int cond_wait_until(MucCond* cond, MucMutex* mutex, uint64_t deadline_ns) {
  const uint64_t now = monotonic_now_ns();
  if (now >= deadline_ns) return 1;
  const uint64_t remaining = deadline_ns - now;
#if defined(_WIN32)
  DWORD ms = (DWORD)((remaining + 999999ull) / 1000000ull);
  if (ms == 0) ms = 1;
  const BOOL woken = SleepConditionVariableCS(cond, mutex, ms);
  return woken == 0 ? 1 : 0;
#else
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  const uint64_t real_ns =
      (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec + remaining;
  ts.tv_sec = (time_t)(real_ns / 1000000000ull);
  ts.tv_nsec = (long)(real_ns % 1000000000ull);
  return pthread_cond_timedwait(cond, mutex, &ts) == ETIMEDOUT ? 1 : 0;
#endif
}

// Per-waiter futex word block/wake for OS-thread waiters (stage A4): replaces the
// per-waiter condition variable. Windows uses WaitOnAddress (resolved dynamically so no
// extra import library is required), Linux uses FUTEX_WAIT_PRIVATE / FUTEX_WAKE_PRIVATE.
#if defined(_WIN32)
typedef BOOL(WINAPI* MucWaitOnAddressFn)(volatile VOID*, PVOID, SIZE_T, DWORD);
typedef VOID(WINAPI* MucWakeByAddressAllFn)(PVOID);
static MucWaitOnAddressFn g_wait_on_address = NULL;
static MucWakeByAddressAllFn g_wake_by_address_all = NULL;

static void init_wait_address_api(void) {
  // WaitOnAddress/WakeByAddressAll live in kernelbase.dll (Windows 8+); kernel32.dll does
  // not export them on current Windows builds (a kernel32-only lookup returned NULL and
  // silently left OS-thread waiters on the Sleep(1) poll fallback, ~15.6 ms per wake).
  static const char* const modules[] = {"kernelbase.dll", "kernel32.dll"};
  for (size_t i = 0; i < sizeof(modules) / sizeof(modules[0]); ++i) {
    HMODULE kernel = GetModuleHandleA(modules[i]);
    if (kernel == NULL) continue;
    FARPROC wait_proc = GetProcAddress(kernel, "WaitOnAddress");
    FARPROC wake_proc = GetProcAddress(kernel, "WakeByAddressAll");
    if (wait_proc == NULL || wake_proc == NULL) continue;
    memcpy(&g_wait_on_address, &wait_proc, sizeof(wait_proc));
    memcpy(&g_wake_by_address_all, &wake_proc, sizeof(wake_proc));
    return;
  }
}

static void wait_word_block(uint32_t* word, uint32_t snapshot, uint64_t deadline_ns) {
  if (g_wait_on_address == NULL) {  // unsupported OS: coarse fallback poll
    Sleep(1);
    return;
  }
  if (deadline_ns == 0) {
    (void)g_wait_on_address(word, &snapshot, sizeof(snapshot), INFINITE);
    return;
  }
  const uint64_t now = monotonic_now_ns();
  if (deadline_ns <= now) {
    (void)g_wait_on_address(word, &snapshot, sizeof(snapshot), 0);
    return;
  }
  DWORD ms = (DWORD)((deadline_ns - now + 999999ull) / 1000000ull);
  if (ms == 0) ms = 1;
  (void)g_wait_on_address(word, &snapshot, sizeof(snapshot), ms);
}
static void wait_word_wake(uint32_t* word) {
  if (g_wake_by_address_all != NULL) g_wake_by_address_all(word);
}
#elif defined(__APPLE__)
// macOS has no futex syscall. Emulate the word wait with one process-wide mutex and
// condition variable: the atomically updated word decides whether a waiter sleeps, and a
// wake broadcasts to every waiter (each re-checks its own word).
static pthread_mutex_t g_word_wait_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_word_wait_cond = PTHREAD_COND_INITIALIZER;

static void wait_word_block(uint32_t* word, uint32_t snapshot, uint64_t deadline_ns) {
  pthread_mutex_lock(&g_word_wait_mutex);
  while (__atomic_load_n(word, __ATOMIC_ACQUIRE) == snapshot) {
    if (deadline_ns == 0) {
      pthread_cond_wait(&g_word_wait_cond, &g_word_wait_mutex);
      continue;
    }
    const uint64_t now_mono = monotonic_now_ns();
    if (now_mono >= deadline_ns) break;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    const uint64_t real_ns =
        (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    const uint64_t target_ns = real_ns + (deadline_ns - now_mono);
    ts.tv_sec = (time_t)(target_ns / 1000000000ull);
    ts.tv_nsec = (long)(target_ns % 1000000000ull);
    (void)pthread_cond_timedwait(&g_word_wait_cond, &g_word_wait_mutex, &ts);
  }
  pthread_mutex_unlock(&g_word_wait_mutex);
}

static void wait_word_wake(uint32_t* word) {
  (void)word;
  pthread_mutex_lock(&g_word_wait_mutex);
  pthread_cond_broadcast(&g_word_wait_cond);
  pthread_mutex_unlock(&g_word_wait_mutex);
}
#else
static void wait_word_block(uint32_t* word, uint32_t snapshot, uint64_t deadline_ns) {
  struct timespec timeout;
  const struct timespec* timeout_ptr = NULL;
  if (deadline_ns != 0) {
    const uint64_t now = monotonic_now_ns();
    const uint64_t remaining = deadline_ns > now ? deadline_ns - now : 0;
    timeout.tv_sec = (time_t)(remaining / 1000000000ull);
    timeout.tv_nsec = (long)(remaining % 1000000000ull);
    timeout_ptr = &timeout;
  }
  (void)syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, snapshot, timeout_ptr, NULL, 0);
}
static void wait_word_wake(uint32_t* word) {
  (void)syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 0x7fffffff, NULL, NULL, 0);
}
#endif

static void os_sleep_ns(uint64_t nanoseconds) {
#if defined(_WIN32)
  uint64_t ms = (nanoseconds + 999999ull) / 1000000ull;
  if (ms == 0) ms = 1;
  while (ms > 0) {
    const DWORD chunk = ms > 0xFFFFFFFFull ? 0xFFFFFFFFu : (DWORD)ms;
    Sleep(chunk);
    ms -= chunk;
  }
#else
  struct timespec ts;
  ts.tv_sec = (time_t)(nanoseconds / 1000000000ull);
  ts.tv_nsec = (long)(nanoseconds % 1000000000ull);
  while (nanosleep(&ts, &ts) != 0) {
    if (errno != EINTR) break;
  }
#endif
}

#if !defined(_WIN32)
// Per-thread alternate signal stack so a SIGSEGV caused by a fiber stack fault can be
// handled without touching the faulting stack page. Heap-allocated and only its pointer
// lives in TLS: a 64 KiB `_Thread_local` array would inflate the executable's static TLS
// block, so every pthread (including carrier and std.thread roots) would carry 64 KiB of
// TLS and `pthread_create` with a 64 KiB stack would fail with EINVAL (build 927).
#define MUC_SIG_ALT_STACK_BYTES (64u * 1024u)
static _Thread_local char* g_sig_alt_stack = NULL;

static void task_stack_fault_handler(int sig, siginfo_t* info, void* ucontext) {
  (void)ucontext;
  MucTask* current = tls_current;
  const uintptr_t address =
      (uintptr_t)(info != NULL && info->si_addr != NULL ? info->si_addr : NULL);
  if (g_runtime.initialized && current != NULL) {
    MucStack* stack = &current->stack;
    if (stack->stack_low != NULL && stack->stack_high != NULL &&
        address >= (uintptr_t)stack->stack_low &&
        address < (uintptr_t)stack->stack_high) {
      if (stack->commit_low != NULL && address < (uintptr_t)stack->commit_low) {
        const size_t page = stack->page_size != 0 ? stack->page_size : 4096u;
        uintptr_t page_low = address & ~(uintptr_t)(page - 1u);
        if (page_low < (uintptr_t)stack->stack_low) {
          page_low = (uintptr_t)stack->stack_low;
        }
        if (page_low < (uintptr_t)stack->commit_low &&
            stack_commit_range((void*)page_low,
                               (uintptr_t)stack->commit_low - page_low)) {
          stack->commit_low = (void*)page_low;
          return;
        }
      }
      static const char message[] = "muc: task stack overflow\n";
      (void)!write(2, message, sizeof(message) - 1);
      abort();
    }
  }
  // Not a fiber stack fault: restore the default action and re-raise.
  signal(sig, SIG_DFL);
  raise(sig);
}

// Installs the per-thread alternate stack and the process-wide SIGSEGV handler. Called
// on every thread that may execute Mulan code (main, carriers, std.thread roots).
static void install_task_signal_handler(void) {
  if (g_sig_alt_stack == NULL) {
    g_sig_alt_stack = (char*)malloc(MUC_SIG_ALT_STACK_BYTES);
    if (g_sig_alt_stack == NULL) return;
  }
  stack_t alt;
  memset(&alt, 0, sizeof(alt));
  alt.ss_sp = g_sig_alt_stack;
  alt.ss_size = MUC_SIG_ALT_STACK_BYTES;
  alt.ss_flags = 0;
  (void)sigaltstack(&alt, NULL);
  struct sigaction action;
  memset(&action, 0, sizeof(action));
  action.sa_sigaction = task_stack_fault_handler;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&action.sa_mask);
  (void)sigaction(SIGSEGV, &action, NULL);
#if defined(__APPLE__)
  // Darwin arm64 reports protection faults on guard/uncommitted pages as SIGBUS.
  (void)sigaction(SIGBUS, &action, NULL);
#endif
}
#endif

static _Noreturn void runtime_abort(const char* message) {
  fprintf(stderr, "muc: task runtime: %s\n", message);
  fflush(stderr);
  abort();
}

static int current_lock_depth(void) {
  MucTask* task = current_task_tls();
  if (task != NULL) return task->lock_depth;
  if (is_main_thread_tls() && g_runtime.initialized) return g_runtime.root_lock_depth;
  return 0;
}

static void check_no_yield_locked(void) {
#ifdef MUC_TASK_DEBUG
  if (current_lock_depth() > 0) {
    runtime_abort("yield inside shared class lock");
  }
#endif
}

void muc_task_lock_enter(void) {
  if (!g_runtime.initialized) return;
  MucTask* task = current_task_tls();
  if (task != NULL) {
    ++task->lock_depth;
    return;
  }
  if (is_main_thread_tls()) ++g_runtime.root_lock_depth;
}

void muc_task_lock_leave(void) {
  if (!g_runtime.initialized) return;
  MucTask* task = current_task_tls();
  if (task != NULL) {
    if (task->lock_depth > 0) --task->lock_depth;
    return;
  }
  if (is_main_thread_tls() && g_runtime.root_lock_depth > 0) {
    --g_runtime.root_lock_depth;
  }
}

int muc_task_current_lock_depth(void) { return current_lock_depth(); }

// Main-context task-local value stored before the runtime is initialized; migrated to
// the main root task's slot when `muc_task_runtime_init` runs (the main context exists
// before the runtime does, so its slot must not silently drop writes).
static void* g_preinit_local;

// Returns the pending-mode exception state block of the current execution context. The
// block is task-local: generated code accesses it through this accessor so the state
// follows a task across carrier migration instead of being pinned to an OS thread.
void* muc_task_exc_state(void) {
  if (g_runtime.initialized) {
    MucTask* task = current_task_tls();
    if (task != NULL) return &task->exc;
    if (is_main_thread_tls()) return &g_runtime.root_task.exc;
  }
  return &tls_exc_fallback;
}

void* muc_task_local_get(void) {
  if (!g_runtime.initialized) return g_preinit_local;
  MucTask* task = current_task_tls();
  if (task != NULL) return task->local;
  if (is_main_thread_tls()) return g_runtime.root_local;
  return NULL;
}

void muc_task_local_set(void* value) {
  if (!g_runtime.initialized) {
    g_preinit_local = value;
    return;
  }
  MucTask* task = current_task_tls();
  if (task != NULL) {
    task->local = value;
    return;
  }
  if (is_main_thread_tls()) g_runtime.root_local = value;
}

static size_t platform_page_size(void) {
#if defined(_WIN32)
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return info.dwPageSize != 0 ? (size_t)info.dwPageSize : 4096u;
#else
  const long size = sysconf(_SC_PAGESIZE);
  return size > 0 ? (size_t)size : 4096u;
#endif
}

static size_t hardware_carrier_count(void) {
#if defined(_WIN32)
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  size_t count = info.dwNumberOfProcessors;
#else
  const long count_value = sysconf(_SC_NPROCESSORS_ONLN);
  size_t count = count_value > 0 ? (size_t)count_value : 1u;
#endif
  if (count == 0) count = 1;
  if (count > MUC_TASK_CPUS_MAX) count = MUC_TASK_CPUS_MAX;
  return count;
}

static int stack_size_class(size_t usable) {
  size_t size = MUC_STACK_CLASS_MIN_BYTES;
  for (int i = 0; i < (int)MUC_STACK_CLASS_COUNT; ++i) {
    if (usable <= size) return i;
    size <<= 1;
  }
  return -1;
}

static size_t stack_check_margin(const MucStack* stack) {
  size_t margin = MUC_TASK_STACK_CHECK_MARGIN_BYTES;
  // Small size classes (16/32 KiB) cannot reserve the full 32 KiB margin; cap it at a
  // quarter of the usable stack so the documented minimum stack still runs normally.
  const size_t cap = stack->usable_bytes / 4u;
  if (cap < margin) margin = cap;
  // Raise the margin to a page only when that leaves at least half of the stack usable;
  // on 16 KiB-page targets the minimum 16 KiB stack is exactly one page.
  if (margin < stack->page_size && stack->page_size <= stack->usable_bytes / 2u) {
    margin = stack->page_size;
  }
  if (margin == 0) margin = MUC_TASK_STACK_CHECK_MARGIN_BYTES;
  return margin;
}

// Commits `bytes` (page aligned) of a reserved stack range as RW stack memory.
static int stack_commit_range(void* low, size_t bytes) {
  if (bytes == 0) return 1;
#if defined(_WIN32)
  return VirtualAlloc(low, bytes, MEM_COMMIT, PAGE_READWRITE) != NULL;
#else
  return mprotect(low, bytes, PROT_READ | PROT_WRITE) == 0;
#endif
}

static MucTaskStatus stack_alloc(size_t requested, MucStack* out) {
  memset(out, 0, sizeof(*out));
  out->pool_class = -1;
  const size_t page = platform_page_size();
  if (requested > SIZE_MAX - (page - 1)) return MUC_TASK_ERR_STACK_SIZE;
  size_t usable = (requested + page - 1) / page * page;
  const int pool_class = stack_size_class(usable);
  if (pool_class >= 0) usable = (size_t)MUC_STACK_CLASS_MIN_BYTES << pool_class;

  // Reuse a cached stack of the same size class from the current carrier's pool.
  MucCarrier* carrier = current_carrier_tls();
  if (pool_class >= 0 && carrier != NULL && g_runtime.initialized) {
    MucStackPoolEntry* entry = carrier->stack_pool[pool_class];
    if (entry != NULL) {
      carrier->stack_pool[pool_class] = entry->next;
      carrier->stack_pool_count[pool_class] -= 1;
      *out = entry->stack;
      free(entry);
      return MUC_TASK_OK;
    }
  }

  const size_t guard = page * MUC_TASK_STACK_GUARD_PAGES;
  if (usable > SIZE_MAX - guard) return MUC_TASK_ERR_STACK_SIZE;
  const size_t reserve_size = usable + guard;
  size_t initial = usable < MUC_STACK_INITIAL_COMMIT_BYTES ? usable
                                                           : MUC_STACK_INITIAL_COMMIT_BYTES;
  initial = (initial + page - 1) / page * page;

#if defined(_WIN32)
  void* base = VirtualAlloc(NULL, reserve_size, MEM_RESERVE, PAGE_NOACCESS);
  if (base == NULL) return MUC_TASK_ERR_OUT_OF_MEMORY;
  if (!stack_commit_range((char*)base + reserve_size - initial, initial)) {
    VirtualFree(base, 0, MEM_RELEASE);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
#else
  int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(MAP_NORESERVE)
  flags |= MAP_NORESERVE;
#endif
  void* base = mmap(NULL, reserve_size, PROT_NONE, flags, -1, 0);
  if (base == MAP_FAILED) return MUC_TASK_ERR_OUT_OF_MEMORY;
  if (!stack_commit_range((char*)base + reserve_size - initial, initial)) {
    munmap(base, reserve_size);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
#endif
  out->reserve_base = base;
  out->reserve_size = reserve_size;
  out->stack_low = (char*)base + guard;
  out->stack_high = (char*)base + reserve_size;
  out->commit_low = (char*)base + reserve_size - initial;
  out->usable_bytes = usable;
  out->page_size = page;
  out->pool_class = pool_class;
  return MUC_TASK_OK;
}

// Releases the reserved virtual range without touching the per-carrier pool.
static void stack_destroy(MucStack* stack) {
  if (stack->reserve_base == NULL) return;
#if defined(_WIN32)
  VirtualFree(stack->reserve_base, 0, MEM_RELEASE);
#else
  munmap(stack->reserve_base, stack->reserve_size);
#endif
  memset(stack, 0, sizeof(*stack));
  stack->pool_class = -1;
}

// Pushes an eligible stack into the current carrier's size-class pool; otherwise
// releases it to the OS.
static void stack_free(MucStack* stack) {
  if (stack->reserve_base == NULL) return;
  const int cls = stack->pool_class;
  MucCarrier* carrier = current_carrier_tls();
  if (cls >= 0 && cls < (int)MUC_STACK_CLASS_COUNT && carrier != NULL &&
      g_runtime.initialized &&
      carrier->stack_pool_count[cls] < MUC_STACK_POOL_PER_CLASS) {
    MucStackPoolEntry* entry = (MucStackPoolEntry*)malloc(sizeof(*entry));
    if (entry != NULL) {
      entry->stack = *stack;
      entry->next = carrier->stack_pool[cls];
      carrier->stack_pool[cls] = entry;
      carrier->stack_pool_count[cls] += 1;
      memset(stack, 0, sizeof(*stack));
      stack->pool_class = -1;
      return;
    }
  }
  stack_destroy(stack);
}

// Frees every cached stack. Called at runtime shutdown after carrier threads stopped.
static void stack_pools_clear(void) {
  for (size_t c = 0; c < g_runtime.carrier_count; ++c) {
    for (size_t i = 0; i < MUC_STACK_CLASS_COUNT; ++i) {
      MucStackPoolEntry* entry = g_runtime.carriers[c].stack_pool[i];
      while (entry != NULL) {
        MucStackPoolEntry* next = entry->next;
        stack_destroy(&entry->stack);
        free(entry);
        entry = next;
      }
      g_runtime.carriers[c].stack_pool[i] = NULL;
      g_runtime.carriers[c].stack_pool_count[i] = 0;
    }
  }
}

static void queue_push_back(MucTaskQueue* queue, MucTask* task) {
  task->ready_next = NULL;
  task->ready_prev = queue->tail;
  if (queue->tail != NULL) {
    queue->tail->ready_next = task;
  } else {
    queue->head = task;
  }
  queue->tail = task;
  ++queue->count;
}

static MucTask* queue_pop_front(MucTaskQueue* queue) {
  MucTask* task = queue->head;
  if (task == NULL) return NULL;
  queue->head = task->ready_next;
  if (queue->head != NULL) {
    queue->head->ready_prev = NULL;
  } else {
    queue->tail = NULL;
  }
  task->ready_next = NULL;
  task->ready_prev = NULL;
  --queue->count;
  return task;
}

static size_t ready_task_count_locked(void) {
  size_t count = g_runtime.global_queue.count;
  for (size_t i = 0; i < g_runtime.carrier_count; ++i) {
    count += g_runtime.carriers[i].queue.count;
  }
  return count;
}

// Removes `carrier` from the intrusive idle list if it is on it.
static void idle_list_remove_locked(MucCarrier* carrier) {
  if (!carrier->in_idle_list) return;
  MucCarrier** slot = &g_runtime.idle_carriers;
  while (*slot != NULL) {
    if (*slot == carrier) {
      *slot = carrier->idle_next;
      break;
    }
    slot = &(*slot)->idle_next;
  }
  carrier->idle_next = NULL;
  carrier->in_idle_list = 0;
}

// Wakes exactly one sleeping carrier (targeted wake: no thundering herd).
static void wake_one_idle_carrier_locked(void) {
  MucCarrier* carrier = g_runtime.idle_carriers;
  if (carrier == NULL) return;
  g_runtime.idle_carriers = carrier->idle_next;
  carrier->idle_next = NULL;
  carrier->in_idle_list = 0;
  cond_signal(&carrier->cond);
}

// Carrier 0 handles the pinned root task; wake it specifically when the root becomes READY.
static void wake_carrier0_locked(void) {
  MucCarrier* carrier = &g_runtime.carriers[0];
  idle_list_remove_locked(carrier);
  cond_signal(&carrier->cond);
}

static void wake_all_carriers_locked(void) {
  while (g_runtime.idle_carriers != NULL) {
    MucCarrier* carrier = g_runtime.idle_carriers;
    g_runtime.idle_carriers = carrier->idle_next;
    carrier->idle_next = NULL;
    carrier->in_idle_list = 0;
    cond_signal(&carrier->cond);
  }
  cond_signal(&g_runtime.carriers[0].cond);
}

static void enqueue_task_locked(MucTask* task) {
  g_runtime.activity_epoch += 1;
  // The root task is pinned to carrier 0 and never enters a shared queue; the carrier-0
  // dispatcher picks it up whenever it is READY. Only carrier 0 can make progress on it.
  if (task == &g_runtime.root_task) {
    wake_carrier0_locked();
    return;
  }
  if (current_carrier_tls() != NULL) {
    queue_push_back(&current_carrier_tls()->queue, task);
  } else {
    queue_push_back(&g_runtime.global_queue, task);
  }
  wake_one_idle_carrier_locked();
}

static MucTask* carrier_take_task_locked(MucCarrier* carrier) {
  MucTask* task = queue_pop_front(&carrier->queue);
  if (task == NULL) task = queue_pop_front(&g_runtime.global_queue);
  if (task == NULL) {
    for (size_t step = 1; step < g_runtime.carrier_count; ++step) {
      MucCarrier* victim =
          &g_runtime.carriers[(carrier->index + step) % g_runtime.carrier_count];
      if (victim->queue.count == 0) continue;
      task = queue_pop_front(&victim->queue);
      if (task != NULL) break;
    }
  }
  if (task != NULL) {
    task->state = MUC_TASK_RUNNING;
    task->running_on = carrier;
    task->slice_start_ns = 0;
    task->poll_ticks = 0;
    ++g_runtime.running_tasks;
    carrier->current_task = task;
    carrier->dispatch_ns = monotonic_now_ns();
    carrier->stall_reported = 0;
    g_runtime.activity_epoch += 1;
  }
  return task;
}

static void wake_task_locked(MucTask* task) {
  if (task->state != MUC_TASK_BLOCKED) return;
  task->state = MUC_TASK_READY;
  g_runtime.activity_epoch += 1;
  if (task->thread_root) {
    // OS-thread root tasks cannot re-enter the carrier queues: block the thread on its
    // stack-local condition variable instead.
    if (task->thread_wait_cond != NULL) cond_broadcast(task->thread_wait_cond);
    return;
  }
  if (task->running_on == NULL) enqueue_task_locked(task);
}

// Completes wait32/wait_many waiters on `address`; the caller holds wait_lock.
static void wake32_locked(void* address, int32_t count);

static void wake_waiters_locked(MucTask** waiters) {
  MucTask* task = *waiters;
  *waiters = NULL;
  while (task != NULL) {
    MucTask* next = task->wait_next;
    task->wait_next = NULL;
    wake_task_locked(task);
    task = next;
  }
}

static void wait_node_unlink_links_locked(MucWaitNode* node) {
  for (size_t i = 0; i < node->link_count; ++i) {
    wait_link_remove_locked(&node->links[i]);
  }
}

// Defined with the runtime monitor below: tells the monitor thread that a timer was armed
// so it re-evaluates its next wake-up (called with timer_lock held; takes only the monitor
// mutex, so timer_lock -> monitor.mutex is the fixed nesting order).
static void monitor_note_timer(void);

static void timer_insert_locked(MucTimer* timer) {
  MucTimer* cur = g_runtime.timers;
  timer->armed = 1;
  timer->prev = NULL;
  if (cur == NULL || timer->deadline_ns < cur->deadline_ns) {
    timer->next = cur;
    if (cur != NULL) cur->prev = timer;
    g_runtime.timers = timer;
  } else {
    while (cur->next != NULL && cur->next->deadline_ns <= timer->deadline_ns) {
      cur = cur->next;
    }
    timer->next = cur->next;
    if (cur->next != NULL) cur->next->prev = timer;
    cur->next = timer;
    timer->prev = cur;
  }
  monitor_note_timer();
}

static void timer_remove_locked(MucTimer* timer) {
  if (!timer->armed) return;
  if (timer->prev != NULL) {
    timer->prev->next = timer->next;
  } else {
    g_runtime.timers = timer->next;
  }
  if (timer->next != NULL) timer->next->prev = timer->prev;
  timer->next = NULL;
  timer->prev = NULL;
  timer->armed = 0;
}

// Deadline of the earliest armed timer (0 when the queue is empty). Takes timer_lock, so
// callers must not hold the scheduler lock.
static uint64_t timer_next_deadline(void) {
  mutex_lock(&g_runtime.timer_lock);
  const uint64_t deadline = g_runtime.timers != NULL ? g_runtime.timers->deadline_ns : 0;
  mutex_unlock(&g_runtime.timer_lock);
  return deadline;
}

// Completes a waiting node exactly once: marks it woken with `status`, unlinks its
// registrations, disarms its timer and wakes the waiter. The caller holds wait_lock;
// timer_lock (to unlink the node's timer) and the scheduler lock (to wake the task) are
// taken nested in the documented order.
static void wait_node_complete_locked(MucWaitNode* node, int status, size_t index) {
  if (node->woken) return;
  node->woken = 1;
  node->status = status;
  node->woken_index = index;
  wait_node_unlink_links_locked(node);
  if (node->timer.armed) {
    mutex_lock(&g_runtime.timer_lock);
    timer_remove_locked(&node->timer);
    mutex_unlock(&g_runtime.timer_lock);
  }
  MucTask* task = node->task;
  if (task != NULL) {
    mutex_lock(&g_runtime.lock);
    wake_task_locked(task);
    mutex_unlock(&g_runtime.lock);
  } else {
    // OS-thread waiter: bump the node's futex word and wake the platform waiter.
    __atomic_fetch_add(&node->futex_word, 1u, __ATOMIC_RELEASE);
    wait_word_wake(&node->futex_word);
  }
}

// Wakes every timer whose deadline has passed. Takes the locks it needs itself
// (wait_lock -> timer_lock, with the scheduler lock nested when waking a task), so
// callers must not hold any runtime lock.
static void timer_advance(uint64_t now_ns) {
  mutex_lock(&g_runtime.wait_lock);
  mutex_lock(&g_runtime.timer_lock);
  while (g_runtime.timers != NULL && g_runtime.timers->deadline_ns <= now_ns) {
    MucTimer* timer = g_runtime.timers;
    timer_remove_locked(timer);
    if (timer->owner != NULL) {
      // The timer was removed above, so completion skips the (now disarmed) timer.
      wait_node_complete_locked(timer->owner, MUC_WAIT_TIMEOUT, 0);
    } else if (timer->sleep_task != NULL) {
      mutex_lock(&g_runtime.lock);
      wake_task_locked(timer->sleep_task);
      mutex_unlock(&g_runtime.lock);
    }
  }
  mutex_unlock(&g_runtime.timer_lock);
  mutex_unlock(&g_runtime.wait_lock);
}

// ---- I/O reactor core (stage A6) ----
// One runtime-owned reactor thread multiplexes OS completion/readiness events (Windows:
// IOCP completion port; Linux: epoll loop + eventfd wake-up) and resumes tasks parked in
// muc_rt_io_wait through the same wait-node/timer machinery as wait32/wait_many.

typedef struct MucReactorWaiter {
  struct MucReactorWaiter* next;
  struct MucReactorWaiter* prev;
  uint64_t key;
  MucWaitNode* node;  // waiting context's stack node (woken via wait_node_complete_locked)
  MucIoCompletion completion;  // details copied in by the delivering completion
} MucReactorWaiter;

#if !defined(_WIN32)
typedef struct MucPendingKey {
  struct MucPendingKey* next;
  uint64_t key;
} MucPendingKey;
#endif

typedef struct MucReactor {
  int started;
  int shutdown;
#if defined(_WIN32)
  HANDLE iocp;
  MucThread thread;
#else
#if defined(__APPLE__)
  int kq;
  int wake_fd;   // read end of the wake-up pipe
  int wake_wfd;  // write end of the wake-up pipe
#else
  int epfd;
  int wake_fd;
#endif
  pthread_t thread;
  MucPendingKey* pending_head;
  MucPendingKey* pending_tail;
#endif
  MucReactorWaiter* waiters;  // protected by g_runtime.wait_lock
} MucReactor;

static MucReactor g_reactor;

// Delivers one completion for `key` to every waiter registered on it (all waiters on a
// key see the same details; the caller must not hold any runtime lock).
static void reactor_deliver_key(uint64_t key, uint64_t bytes, uint32_t error,
                                void* overlapped) {
  mutex_lock(&g_runtime.wait_lock);
  for (MucReactorWaiter* waiter = g_reactor.waiters; waiter != NULL; waiter = waiter->next) {
    if (waiter->key != key) continue;
    MucWaitNode* node = waiter->node;
    if (node->woken) continue;
    waiter->completion.bytes = bytes;
    waiter->completion.error = error;
    waiter->completion.overlapped = overlapped;
    wait_node_complete_locked(node, MUC_WAIT_OK, 0);
  }
  mutex_unlock(&g_runtime.wait_lock);
}

static void reactor_waiter_remove_locked(MucReactorWaiter* waiter) {
  if (waiter->prev != NULL) {
    waiter->prev->next = waiter->next;
  } else if (g_reactor.waiters == waiter) {
    g_reactor.waiters = waiter->next;
  }
  if (waiter->next != NULL) waiter->next->prev = waiter->prev;
  waiter->prev = NULL;
  waiter->next = NULL;
}

#if defined(_WIN32)
static DWORD WINAPI reactor_thread_entry(LPVOID argument) {
  (void)argument;
  for (;;) {
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    LPOVERLAPPED overlapped = NULL;
    const BOOL ok =
        GetQueuedCompletionStatus(g_reactor.iocp, &bytes, &key, &overlapped, INFINITE);
    if (overlapped == NULL) {
      // Runtime-posted packet (PostQueuedCompletionStatus): key 0 is the shutdown
      // sentinel; a failed dequeue reports no overlapped pointer either and is ignored.
      if (!ok) continue;
      if (key == 0) break;
      reactor_deliver_key((uint64_t)key, (uint64_t)bytes, 0u, NULL);
      continue;
    }
    // An overlapped operation completed. A failed or cancelled operation makes
    // GetQueuedCompletionStatus return FALSE with GetLastError() set (a request cancelled
    // via CancelIoEx reports ERROR_OPERATION_ABORTED), but the packet still carries the
    // completion key and the OVERLAPPED: deliver it with the error instead of dropping it.
    const uint32_t error = ok ? 0u : (uint32_t)GetLastError();
    if (key != 0) {
      reactor_deliver_key((uint64_t)key, (uint64_t)bytes, error,
                          (void*)(uintptr_t)overlapped);
    }
  }
  return 0;
}
#else
// Drains reactor-internal completions (muc_rt_io_complete); returns 1 when shutdown was
// requested and the loop should stop after draining.
static int reactor_drain_pending(void) {
  mutex_lock(&g_runtime.wait_lock);
  MucPendingKey* head = g_reactor.pending_head;
  g_reactor.pending_head = NULL;
  g_reactor.pending_tail = NULL;
  const int stop = g_reactor.shutdown;
  mutex_unlock(&g_runtime.wait_lock);
  while (head != NULL) {
    MucPendingKey* next = head->next;
    reactor_deliver_key(head->key, 0u, 0u, NULL);
    free(head);
    head = next;
  }
  return stop;
}

#if defined(__APPLE__)
static void* reactor_thread_entry(void* argument) {
  (void)argument;
  struct kevent events[16];
  for (;;) {
    const int ready = kevent(g_reactor.kq, NULL, 0, events, 16, NULL);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    int stop = 0;
    for (int i = 0; i < ready; ++i) {
      if (events[i].filter == EVFILT_READ &&
          (int)events[i].ident == g_reactor.wake_fd) {
        char drain[64];
        while (read(g_reactor.wake_fd, drain, sizeof(drain)) > 0) {
        }
        stop = reactor_drain_pending();
      } else if (events[i].filter == EVFILT_READ) {
        // EV_ONESHOT removed the watch on delivery; udata carries the completion key.
        const uint64_t key = (uint64_t)(uintptr_t)events[i].udata;
        if (key != 0) reactor_deliver_key(key, 0u, 0u, NULL);
      }
    }
    if (stop) break;
  }
  return NULL;
}
#else
static void* reactor_thread_entry(void* argument) {
  (void)argument;
  struct epoll_event events[16];
  for (;;) {
    const int ready = epoll_wait(g_reactor.epfd, events, 16, -1);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    int stop = 0;
    for (int i = 0; i < ready; ++i) {
      if (events[i].data.fd == g_reactor.wake_fd) {
        uint64_t value = 0;
        (void)!read(g_reactor.wake_fd, &value, sizeof(value));
        stop = reactor_drain_pending();
      } else {
        // muc_rt_io_watch_fd packing: low 32 bits fd, high 32 bits completion key.
        const uint64_t packed = events[i].data.u64;
        const int fd = (int)(uint32_t)packed;
        const uint64_t key = packed >> 32;
        (void)epoll_ctl(g_reactor.epfd, EPOLL_CTL_DEL, fd, NULL);
        reactor_deliver_key(key, 0u, 0u, NULL);
      }
    }
    if (stop) break;
  }
  return NULL;
}
#endif
#endif

// Caller holds g_runtime.wait_lock.
static int reactor_ensure_started_locked(void) {
  if (g_reactor.started) return 1;
#if defined(_WIN32)
  g_reactor.iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
  if (g_reactor.iocp == NULL) return 0;
  g_reactor.thread = CreateThread(NULL, 0, reactor_thread_entry, NULL, 0, NULL);
  if (g_reactor.thread == NULL) {
    CloseHandle(g_reactor.iocp);
    g_reactor.iocp = NULL;
    return 0;
  }
#elif defined(__APPLE__)
  g_reactor.kq = kqueue();
  if (g_reactor.kq < 0) return 0;
  int fds[2];
  if (pipe(fds) != 0) {
    close(g_reactor.kq);
    g_reactor.kq = -1;
    return 0;
  }
  g_reactor.wake_fd = fds[0];
  g_reactor.wake_wfd = fds[1];
  for (int i = 0; i < 2; ++i) {
    const int flags = fcntl(fds[i], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fds[i], F_SETFL, flags | O_NONBLOCK);
    (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
  }
  struct kevent wake_event;
  EV_SET(&wake_event, (uintptr_t)g_reactor.wake_fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0,
         NULL);
  if (kevent(g_reactor.kq, &wake_event, 1, NULL, 0, NULL) != 0 ||
      pthread_create(&g_reactor.thread, NULL, reactor_thread_entry, NULL) != 0) {
    close(g_reactor.wake_wfd);
    close(g_reactor.wake_fd);
    close(g_reactor.kq);
    g_reactor.wake_wfd = -1;
    g_reactor.wake_fd = -1;
    g_reactor.kq = -1;
    return 0;
  }
#else
  g_reactor.epfd = epoll_create1(EPOLL_CLOEXEC);
  if (g_reactor.epfd < 0) return 0;
  g_reactor.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (g_reactor.wake_fd < 0) {
    close(g_reactor.epfd);
    g_reactor.epfd = -1;
    return 0;
  }
  struct epoll_event wake_event;
  memset(&wake_event, 0, sizeof(wake_event));
  wake_event.events = EPOLLIN;
  wake_event.data.fd = g_reactor.wake_fd;
  if (epoll_ctl(g_reactor.epfd, EPOLL_CTL_ADD, g_reactor.wake_fd, &wake_event) != 0 ||
      pthread_create(&g_reactor.thread, NULL, reactor_thread_entry, NULL) != 0) {
    close(g_reactor.wake_fd);
    close(g_reactor.epfd);
    g_reactor.wake_fd = -1;
    g_reactor.epfd = -1;
    return 0;
  }
#endif
  g_reactor.started = 1;
  return 1;
}

MucWaitStatus muc_rt_io_wait(uint64_t key, int64_t timeout_ns) {
  return muc_rt_io_wait_ex(key, timeout_ns, NULL);
}

MucWaitStatus muc_rt_io_wait_ex(uint64_t key, int64_t timeout_ns, MucIoCompletion* out) {
  if (out != NULL) memset(out, 0, sizeof(*out));
  if (key == 0) return MUC_WAIT_INVALID;
  check_no_yield_locked();
  if (!g_runtime.initialized) {
    if (muc_task_runtime_init() != MUC_TASK_OK) return MUC_WAIT_INVALID;
  }
  if (timeout_ns == 0) return MUC_WAIT_TIMEOUT;
  const int carrier_task = tls_current != NULL && tls_carrier != NULL;
  MucWaitNode node;
  memset(&node, 0, sizeof(node));
  if (carrier_task) {
    node.task = current_task_tls();
  }
  MucReactorWaiter waiter;
  memset(&waiter, 0, sizeof(waiter));
  waiter.key = key;
  waiter.node = &node;
  const uint64_t deadline_ns =
      timeout_ns > 0 ? monotonic_now_ns() + (uint64_t)timeout_ns : 0;

  mutex_lock(&g_runtime.wait_lock);
  if (!reactor_ensure_started_locked()) {
    mutex_unlock(&g_runtime.wait_lock);
    return MUC_WAIT_INVALID;
  }
  waiter.next = g_reactor.waiters;
  if (g_reactor.waiters != NULL) g_reactor.waiters->prev = &waiter;
  g_reactor.waiters = &waiter;
  if (carrier_task) {
    if (deadline_ns != 0) {
      mutex_lock(&g_runtime.timer_lock);
      node.timer.deadline_ns = deadline_ns;
      node.timer.owner = &node;
      timer_insert_locked(&node.timer);
      mutex_unlock(&g_runtime.timer_lock);
    }
    check_no_yield_locked();
    mutex_lock(&g_runtime.lock);
    node.task->state = MUC_TASK_BLOCKED;
    mutex_unlock(&g_runtime.lock);
    mutex_unlock(&g_runtime.wait_lock);
    muc_ctx_switch(&node.task->context, &current_carrier_tls()->root_context);
    mutex_lock(&g_runtime.wait_lock);
    reactor_waiter_remove_locked(&waiter);
    if (node.timer.armed) {
      mutex_lock(&g_runtime.timer_lock);
      timer_remove_locked(&node.timer);
      mutex_unlock(&g_runtime.timer_lock);
    }
    const int status = node.status;
    if (status == MUC_WAIT_OK && out != NULL) *out = waiter.completion;
    mutex_unlock(&g_runtime.wait_lock);
    return (MucWaitStatus)status;
  }
  while (!node.woken) {
    const uint32_t snapshot = __atomic_load_n(&node.futex_word, __ATOMIC_ACQUIRE);
    mutex_unlock(&g_runtime.wait_lock);
    wait_word_block(&node.futex_word, snapshot, deadline_ns);
    mutex_lock(&g_runtime.wait_lock);
    if (!node.woken && deadline_ns != 0 && monotonic_now_ns() >= deadline_ns) {
      node.woken = 1;
      node.status = MUC_WAIT_TIMEOUT;
      node.woken_index = 0;
    }
  }
  reactor_waiter_remove_locked(&waiter);
  const int status = node.status;
  if (status == MUC_WAIT_OK && out != NULL) *out = waiter.completion;
  mutex_unlock(&g_runtime.wait_lock);
  return (MucWaitStatus)status;
}

void muc_rt_io_complete(uint64_t key) {
  if (key == 0 || !g_runtime.initialized) return;
  mutex_lock(&g_runtime.wait_lock);
  if (!g_reactor.started) {
    mutex_unlock(&g_runtime.wait_lock);
    return;
  }
#if defined(_WIN32)
  (void)PostQueuedCompletionStatus(g_reactor.iocp, 0, (ULONG_PTR)key, NULL);
#else
  MucPendingKey* pending = (MucPendingKey*)malloc(sizeof(*pending));
  if (pending != NULL) {
    pending->key = key;
    pending->next = NULL;
    if (g_reactor.pending_tail == NULL) {
      g_reactor.pending_head = pending;
    } else {
      g_reactor.pending_tail->next = pending;
    }
    g_reactor.pending_tail = pending;
    const uint64_t one = 1;
#if defined(__APPLE__)
    (void)!write(g_reactor.wake_wfd, &one, sizeof(one));
#else
    (void)!write(g_reactor.wake_fd, &one, sizeof(one));
#endif
  }
#endif
  mutex_unlock(&g_runtime.wait_lock);
}

MucTaskStatus muc_rt_io_watch_fd(int fd, uint64_t key) {
#if defined(_WIN32)
  (void)fd;
  (void)key;
  return MUC_TASK_ERR_INVALID_ARGUMENT;
#else
  if (fd < 0 || key == 0) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (!g_runtime.initialized) {
    if (muc_task_runtime_init() != MUC_TASK_OK) return MUC_TASK_ERR_INVALID_ARGUMENT;
  }
  mutex_lock(&g_runtime.wait_lock);
  int ok = reactor_ensure_started_locked();
  if (ok) {
#if defined(__APPLE__)
    // EV_ONESHOT deletes the watch after the reactor retrieves the event, matching the
    // epoll EPOLLONESHOT + EPOLL_CTL_DEL path.
    struct kevent event;
    EV_SET(&event, (uintptr_t)fd, EVFILT_READ, EV_ADD | EV_ENABLE | EV_ONESHOT, 0, 0,
           (void*)(uintptr_t)key);
    if (kevent(g_reactor.kq, &event, 1, NULL, 0, NULL) != 0) ok = 0;
#else
    if (key > 0xffffffffull) {
      ok = 0;
    } else {
      struct epoll_event event;
      memset(&event, 0, sizeof(event));
      event.events = EPOLLIN | EPOLLONESHOT;
      event.data.u64 = (key << 32) | (uint32_t)fd;
      if (epoll_ctl(g_reactor.epfd, EPOLL_CTL_ADD, fd, &event) != 0) ok = 0;
    }
#endif
  }
  mutex_unlock(&g_runtime.wait_lock);
  return ok ? MUC_TASK_OK : MUC_TASK_ERR_INVALID_ARGUMENT;
#endif
}

#if defined(_WIN32)
MucTaskStatus muc_rt_io_register_handle(void* handle, uint64_t key) {
  if (handle == NULL || key == 0) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (!g_runtime.initialized) {
    if (muc_task_runtime_init() != MUC_TASK_OK) return MUC_TASK_ERR_INVALID_ARGUMENT;
  }
  mutex_lock(&g_runtime.wait_lock);
  int ok = reactor_ensure_started_locked();
  if (ok) {
    ok = CreateIoCompletionPort((HANDLE)handle, g_reactor.iocp, (ULONG_PTR)key, 0) != NULL;
  }
  mutex_unlock(&g_runtime.wait_lock);
  return ok ? MUC_TASK_OK : MUC_TASK_ERR_INVALID_ARGUMENT;
}

MucTaskStatus muc_rt_io_submit(uint64_t key, void* overlapped, uint64_t bytes) {
  if (key == 0) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (!g_runtime.initialized) {
    if (muc_task_runtime_init() != MUC_TASK_OK) return MUC_TASK_ERR_INVALID_ARGUMENT;
  }
  mutex_lock(&g_runtime.wait_lock);
  int ok = reactor_ensure_started_locked();
  if (ok) {
    ok = PostQueuedCompletionStatus(g_reactor.iocp, (DWORD)bytes, (ULONG_PTR)key,
                                    (LPOVERLAPPED)overlapped) != FALSE;
  }
  mutex_unlock(&g_runtime.wait_lock);
  return ok ? MUC_TASK_OK : MUC_TASK_ERR_INVALID_ARGUMENT;
}
#else
MucTaskStatus muc_rt_io_register_handle(void* handle, uint64_t key) {
  (void)handle;
  (void)key;
  return MUC_TASK_ERR_INVALID_ARGUMENT;
}

MucTaskStatus muc_rt_io_submit(uint64_t key, void* overlapped, uint64_t bytes) {
  (void)key;
  (void)overlapped;
  (void)bytes;
  return MUC_TASK_ERR_INVALID_ARGUMENT;
}
#endif

static void reactor_shutdown(void) {
  if (!g_reactor.started) return;
  mutex_lock(&g_runtime.wait_lock);
  g_reactor.shutdown = 1;
#if defined(_WIN32)
  (void)PostQueuedCompletionStatus(g_reactor.iocp, 0, 0, NULL);
#else
  const uint64_t one = 1;
#if defined(__APPLE__)
  (void)!write(g_reactor.wake_wfd, &one, sizeof(one));
#else
  (void)!write(g_reactor.wake_fd, &one, sizeof(one));
#endif
#endif
  mutex_unlock(&g_runtime.wait_lock);
#if defined(_WIN32)
  WaitForSingleObject(g_reactor.thread, INFINITE);
#else
  pthread_join(g_reactor.thread, NULL);
#endif
  // Tear the reactor down under wait_lock so a concurrent muc_rt_io_complete/submit/wait
  // sees started == 0 after the reset instead of racing the freed handles and lists.
  mutex_lock(&g_runtime.wait_lock);
#if defined(_WIN32)
  CloseHandle(g_reactor.thread);
  CloseHandle(g_reactor.iocp);
#else
#if defined(__APPLE__)
  close(g_reactor.kq);
  close(g_reactor.wake_fd);
  close(g_reactor.wake_wfd);
#else
  close(g_reactor.epfd);
  close(g_reactor.wake_fd);
#endif
  MucPendingKey* pending = g_reactor.pending_head;
  while (pending != NULL) {
    MucPendingKey* next = pending->next;
    free(pending);
    pending = next;
  }
#endif
  memset(&g_reactor, 0, sizeof(g_reactor));
  mutex_unlock(&g_runtime.wait_lock);
}

static int task_finished_locked(const MucTask* task) {
  return task->state == MUC_TASK_DONE && task->running_on == NULL;
}

// Releases a detached task's record outside the scheduler lock (the exception drop hook
// is user code and must not run under the runtime lock).
static void dispose_detached_task(MucTask* task) {
  if (task->exception_present) {
    release_exception_record(task->exception_payload, task->exception_drop);
  }
  stack_free(&task->stack);
  free(task);
}

// Finishes a task after its carrier switch-out. Returns a detached task whose record must
// be released outside the lock (via dispose_detached_task), or NULL. The caller holds the
// scheduler lock; the finish-word publish/wake is done by after_task_switch beforehand.
static MucTask* carrier_after_task_locked(MucTask* task) {
  MucCarrier* carrier = task->running_on;
  if (carrier != NULL) {
    carrier->current_task = NULL;
    carrier->dispatch_ns = 0;
    carrier->stall_reported = 0;
  }
  task->running_on = NULL;
  if (g_runtime.running_tasks > 0) --g_runtime.running_tasks;
  if (task->state == MUC_TASK_READY) {
    enqueue_task_locked(task);
  } else if (task->state == MUC_TASK_DONE) {
    wake_waiters_locked(&task->waiters);
    if (task->detached) {
      if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
      live_task_unlink_locked(task);
      return task;
    }
  }
  return NULL;
}

// Handles a task that switched out on this carrier: re-queues READY tasks and finishes
// DONE tasks. The trampoline marks the task DONE with a release store before switching
// out, so the lock-free state read picks the path: a finished task publishes its finish
// word and wakes finish-word waiters while holding only wait_lock (the completion path
// then nests timer_lock and the scheduler lock in that order). The record stays alive
// until carrier_after_task_locked clears running_on (joiners wait for task_finished_locked
// and detach only sets the flag), so the wake cannot race with the record being freed.
// Returns a detached task whose record must be released outside the locks, or NULL.
static MucTask* after_task_switch(MucTask* next) {
  if (__atomic_load_n(&next->state, __ATOMIC_ACQUIRE) == MUC_TASK_DONE) {
    mutex_lock(&g_runtime.wait_lock);
    __atomic_store_n(&next->finish_word, 1u, __ATOMIC_RELEASE);
    wake32_locked(&next->finish_word, -1);
    mutex_lock(&g_runtime.lock);
    MucTask* detached_done = carrier_after_task_locked(next);
    mutex_unlock(&g_runtime.lock);
    mutex_unlock(&g_runtime.wait_lock);
    return detached_done;
  }
  mutex_lock(&g_runtime.lock);
  MucTask* detached_done = carrier_after_task_locked(next);
  mutex_unlock(&g_runtime.lock);
  return detached_done;
}

void muc_ctx_prepare(MucContext* context, void* stack_top, void* stack_base,
                     void* stack_limit, void* deallocation, void (*entry)(void)) {
  context->stack_base = stack_base;
  context->stack_limit = stack_limit;
  context->deallocation = deallocation;
#if defined(_WIN32)
  uint8_t* frame = (uint8_t*)stack_top - 288;
  memset(frame, 0, 256);
  *(uint32_t*)(frame + 160) = 0x1F80u;
  *(uint16_t*)(frame + 164) = 0x037Fu;
  memcpy(frame + 240, &entry, sizeof(entry));
  context->sp = frame;
#elif defined(__aarch64__)
  // Frame layout must match muc_context_aarch64.S: x30 (the task entry) is at offset 88.
  uint8_t* frame = (uint8_t*)stack_top - 176;
  memset(frame, 0, 176);
  memcpy(frame + 88, &entry, sizeof(entry));
  context->sp = frame;
#else
  uint8_t* frame = (uint8_t*)stack_top - 80;
  memset(frame, 0, 80);
  *(uint32_t*)(frame + 0) = 0x1F80u;
  *(uint16_t*)(frame + 4) = 0x037Fu;
  memcpy(frame + 64, &entry, sizeof(entry));
  context->sp = frame;
#endif
}

static _Noreturn void muc_task_trampoline(void) {
  MucTask* task = current_task_tls();
  if (task == NULL) runtime_abort("task trampoline entered without a current task");
  task->entry(task->argument);
  if (task->argument_release != NULL) task->argument_release(task->argument);
  mutex_lock(&g_runtime.lock);
  __atomic_store_n(&task->state, MUC_TASK_DONE, __ATOMIC_RELEASE);
  mutex_unlock(&g_runtime.lock);
  if (tls_carrier == NULL) runtime_abort("finished task has no carrier context");
  muc_ctx_switch(&task->context, &current_carrier_tls()->root_context);
  runtime_abort("finished task resumed after switching to the carrier root");
}

static void carrier_worker_run(MucCarrier* carrier);

#if defined(_WIN32)
static DWORD WINAPI worker_thread_entry(LPVOID argument) {
  carrier_worker_run((MucCarrier*)argument);
  return 0;
}
static int thread_create(MucThread* thread, MucCarrier* carrier) {
  *thread = CreateThread(NULL, 0, worker_thread_entry, carrier, 0, NULL);
  return *thread != NULL;
}
static void thread_join(MucThread* thread) {
  (void)WaitForSingleObject(*thread, INFINITE);
  CloseHandle(*thread);
  *thread = NULL;
}
#else
static void* worker_thread_entry(void* argument) {
  carrier_worker_run((MucCarrier*)argument);
  return NULL;
}
static int thread_create(MucThread* thread, MucCarrier* carrier) {
  return pthread_create(thread, NULL, worker_thread_entry, carrier) == 0;
}
static void thread_join(MucThread* thread) { (void)pthread_join(*thread, NULL); }
#endif

// ---- Blocking offload pool state (stage A5) ----
typedef struct MucBlockingJob {
  struct MucBlockingJob* next;
  MucBlockingEntry entry;
  void* argument;
  void (*release)(void*);
  int tracked;             // 1 when a handle was returned (join/detach); 0 = fire-and-forget
  uint32_t finished;       // atomic; also the wait32/join poll word
  uint32_t detached;       // atomic: handle detached
  int has_exception;
  const void* exception_type;
  void* exception_payload;
  void (*exception_drop)(void*);
} MucBlockingJob;

typedef struct MucBlockingWorkerNode {
  struct MucBlockingWorkerNode* next;
  void* thread_handle;  // MucOsThread* returned by muc_rt_thread_spawn
} MucBlockingWorkerNode;

typedef struct MucBlockingPool {
  MucMutex lock;
  MucCond cond;
  MucBlockingJob* head;
  MucBlockingJob* tail;
  size_t queue_length;
  MucBlockingWorkerNode* workers;
  size_t worker_count;
  size_t idle_workers;
  size_t active_jobs;  // jobs taken by a worker and not yet finished (deadlock watchdog)
  size_t max_workers;
  int shutdown;
  int initialized;
} MucBlockingPool;

static MucBlockingPool g_blocking;

// ---- Runtime monitor: timer service + carrier watchdog + deadlock watchdog (build 934/935) ----
// One low-frequency runtime-owned thread started at init (MUC_MONITOR=off disables it):
//   - advances expired deadline timers with timer_advance() at the earliest armed deadline,
//     so timeout/sleep expiry no longer depends on some carrier passing its loop;
//   - watchdog: reports a carrier that stays inside one task for longer than
//     MUC_WATCHDOG_MS (default 1000; 0 disables the watchdog, timer service stays): a
//     blocking FFI/syscall on a carrier, non-preemptible code or a lock section. One
//     diagnostic per stall episode (re-armed when the carrier returns to its loop);
//   - deadlock watchdog: when every task is blocked and no timer, reactor waiter, blocking
//     pool job or user std.thread root could wake one (the state stays unchanged, tracked
//     by activity_epoch, for MUC_DEADLOCK_MS; default 1000, 0 disables), prints a deadlock
//     diagnostic and aborts.
// It sleeps on its own mutex/condition variable; that mutex is only taken while holding
// timer_lock (timer insert notification) or by the monitor thread itself, and is never
// held while taking a runtime lock, so it adds no lock-order cycle.
typedef struct MucMonitor {
  MucMutex mutex;
  MucCond cond;
  MucThread thread;
  int started;
  int stop;
  int dirty;  // a timer was armed since the monitor evaluated its wait
  uint64_t watchdog_threshold_ns;  // 0 = watchdog disabled
  uint64_t watchdog_period_ns;
  uint64_t deadlock_grace_ns;  // 0 = deadlock detection disabled
  uint64_t deadlock_period_ns;
  uint64_t no_progress_epoch;      // activity_epoch of the current no-progress window
  uint64_t no_progress_since_ns;   // 0 = no candidate window open
  size_t report_count;  // diagnostic counter (muc_rt_watchdog_report_count)
} MucMonitor;

static MucMonitor g_monitor;

typedef struct MucWatchdogHit {
  size_t carrier;
  uint64_t task_id;
  uint64_t elapsed_ms;
  int lock_depth;
} MucWatchdogHit;

// Caller holds nothing. Takes the scheduler lock only to sample the carrier bookkeeping,
// then prints outside the lock.
static void monitor_watchdog_check(void) {
  enum { MUC_WATCHDOG_MAX_HITS = 8 };
  MucWatchdogHit hits[MUC_WATCHDOG_MAX_HITS];
  size_t hit_count = 0;
  mutex_lock(&g_runtime.lock);
  // Read the clock under the lock: a carrier can dispatch a new task (and refresh its
  // dispatch_ns) after the monitor's own clock read but before the lock is taken, so a
  // stale `now` would be earlier than dispatch_ns and the subtraction would wrap.
  const uint64_t now = monotonic_now_ns();
  for (size_t i = 0; i < g_runtime.carrier_count && hit_count < MUC_WATCHDOG_MAX_HITS; ++i) {
    MucCarrier* carrier = &g_runtime.carriers[i];
    MucTask* task = carrier->current_task;
    if (task == NULL || carrier->stall_reported || carrier->dispatch_ns == 0) continue;
    const uint64_t elapsed = now - carrier->dispatch_ns;
    if (elapsed < g_monitor.watchdog_threshold_ns) continue;
    carrier->stall_reported = 1;
    hits[hit_count].carrier = i;
    hits[hit_count].task_id = task->id;
    hits[hit_count].elapsed_ms = elapsed / 1000000ull;
    hits[hit_count].lock_depth = task->lock_depth;
    hit_count += 1;
  }
  mutex_unlock(&g_runtime.lock);
  for (size_t i = 0; i < hit_count; ++i) {
    fprintf(stderr,
            "muc: watchdog: carrier %llu stuck in task %llu for %llu ms (lock_depth %d): "
            "blocking call on a carrier, non-preemptible code or a long lock section\n",
            (unsigned long long)hits[i].carrier, (unsigned long long)hits[i].task_id,
            (unsigned long long)hits[i].elapsed_ms, hits[i].lock_depth);
    fflush(stderr);
    __atomic_fetch_add(&g_monitor.report_count, 1u, __ATOMIC_RELAXED);
  }
}

// Prints the saved stack (raw return addresses, innermost first) of every blocked carrier
// task plus the main root task when it is blocked. Called from the deadlock watchdog just
// before abort; the deadlock snapshot is stable, so reading saved contexts cannot race a
// resume. Frame-pointer walk; the driver compiles the runtime with
// -fno-omit-frame-pointer and codegen emits frame-pointer=all.
#define MUC_DEADLOCK_TRACE_FRAMES 16u
#define MUC_DEADLOCK_TRACE_TASKS 16u

static void print_blocked_task_stack(uint64_t id, const MucTask* task) {
  uintptr_t frames[MUC_DEADLOCK_TRACE_FRAMES];
  const size_t count = muc_task_suspended_backtrace(task, frames, MUC_DEADLOCK_TRACE_FRAMES);
  if (count == 0) {
    fprintf(stderr, "muc: watchdog:   task %llu blocked (no saved stack)\n",
            (unsigned long long)id);
    return;
  }
  fprintf(stderr, "muc: watchdog:   task %llu blocked (%zu frames):",
          (unsigned long long)id, count);
  for (size_t i = 0; i < count; ++i) fprintf(stderr, " %p", (void*)frames[i]);
  fprintf(stderr, "\n");
}

static void dump_blocked_task_stacks(void) {
  mutex_lock(&g_runtime.lock);
  size_t shown = 0;
  int more = 0;
  for (MucTask* task = g_runtime.live_task_list; task != NULL; task = task->live_next) {
    if (task->state != MUC_TASK_BLOCKED) continue;
    if (shown >= MUC_DEADLOCK_TRACE_TASKS) {
      more = 1;
      break;
    }
    print_blocked_task_stack(task->id, task);
    ++shown;
  }
  if (g_runtime.root_task.state == MUC_TASK_BLOCKED) {
    print_blocked_task_stack(g_runtime.root_task.id, &g_runtime.root_task);
    ++shown;
  }
  if (more) fprintf(stderr, "muc: watchdog:   (more blocked tasks omitted)\n");
  if (shown == 0) fprintf(stderr, "muc: watchdog:   no blocked task to trace\n");
  mutex_unlock(&g_runtime.lock);
}

// Deadlock watchdog: a "candidate" snapshot is one where nothing can make progress:
//   - scheduler: no ready task, no running carrier task, the main root task not READY,
//     no live user std.thread root, and at least one blocked task (live tasks or a blocked
//     main root);
//   - reactor: no I/O waiter registered and no undelivered completion;
//   - timers: armed list empty;
//   - blocking pool: no queued and no active job (idle pool workers are not a wake source).
// A candidate only counts once it has stayed unchanged (same activity_epoch, which is
// bumped on every dispatch, wake and enqueue) for MUC_DEADLOCK_MS; all samples are taken
// without nesting the runtime locks, so the epoch re-check is what rules out a snapshot
// that raced a real transition.
static void monitor_deadlock_check(uint64_t now) {
  int candidate = 0;
  int blocking_initialized = 0;
  uint64_t epoch = 0;
  size_t live = 0;
  mutex_lock(&g_runtime.lock);
  epoch = g_runtime.activity_epoch;
  live = g_runtime.live_tasks;
  blocking_initialized = g_blocking.initialized;
  const int main_blocked = g_runtime.root_task.state == MUC_TASK_BLOCKED ? 1 : 0;
  candidate = ready_task_count_locked() == 0 && g_runtime.running_tasks == 0 &&
              g_runtime.root_task.state != MUC_TASK_READY &&
              g_runtime.thread_roots_live == 0 && (live > 0 || main_blocked);
  mutex_unlock(&g_runtime.lock);
  if (candidate) {
    mutex_lock(&g_runtime.wait_lock);
    candidate = g_reactor.waiters == NULL;
#if !defined(_WIN32)
    if (candidate && g_reactor.pending_head != NULL) candidate = 0;
#endif
    mutex_unlock(&g_runtime.wait_lock);
  }
  if (candidate) {
    mutex_lock(&g_runtime.timer_lock);
    candidate = g_runtime.timers == NULL;
    mutex_unlock(&g_runtime.timer_lock);
  }
  if (candidate && blocking_initialized) {
    mutex_lock(&g_blocking.lock);
    candidate = g_blocking.queue_length == 0 && g_blocking.active_jobs == 0;
    mutex_unlock(&g_blocking.lock);
  }
  if (!candidate) {
    g_monitor.no_progress_epoch = 0;
    g_monitor.no_progress_since_ns = 0;
    return;
  }
  if (g_monitor.no_progress_since_ns == 0 || g_monitor.no_progress_epoch != epoch) {
    g_monitor.no_progress_epoch = epoch;
    g_monitor.no_progress_since_ns = now;
    return;
  }
  if (now - g_monitor.no_progress_since_ns < g_monitor.deadlock_grace_ns) return;
  fprintf(stderr,
          "muc: watchdog: deadlock detected: all tasks are blocked and no timer, I/O "
          "waiter or blocking job can wake them (live tasks: %llu)\n",
          (unsigned long long)live);
  dump_blocked_task_stacks();
  fflush(stderr);
  abort();
}

static void monitor_thread_main(void) {
  const uint64_t start_ns = monotonic_now_ns();
  uint64_t next_watchdog_ns = g_monitor.watchdog_threshold_ns != 0
                                  ? start_ns + g_monitor.watchdog_period_ns
                                  : 0;
  uint64_t next_deadlock_ns = g_monitor.deadlock_grace_ns != 0
                                  ? start_ns + g_monitor.deadlock_period_ns
                                  : 0;
  for (;;) {
    const uint64_t now = monotonic_now_ns();
    timer_advance(now);
    if (next_watchdog_ns != 0 && now >= next_watchdog_ns) {
      next_watchdog_ns = now + g_monitor.watchdog_period_ns;
      monitor_watchdog_check();
    }
    if (next_deadlock_ns != 0 && now >= next_deadlock_ns) {
      next_deadlock_ns = now + g_monitor.deadlock_period_ns;
      monitor_deadlock_check(now);
    }
    uint64_t wake_ns = timer_next_deadline();
    if (next_watchdog_ns != 0 && (wake_ns == 0 || next_watchdog_ns < wake_ns)) {
      wake_ns = next_watchdog_ns;
    }
    if (next_deadlock_ns != 0 && (wake_ns == 0 || next_deadlock_ns < wake_ns)) {
      wake_ns = next_deadlock_ns;
    }
    mutex_lock(&g_monitor.mutex);
    if (g_monitor.stop) {
      mutex_unlock(&g_monitor.mutex);
      break;
    }
    if (g_monitor.dirty) {
      g_monitor.dirty = 0;
      mutex_unlock(&g_monitor.mutex);
      continue;
    }
    if (wake_ns == 0) {
      cond_wait(&g_monitor.cond, &g_monitor.mutex);
    } else {
      cond_wait_until(&g_monitor.cond, &g_monitor.mutex, wake_ns);
    }
    mutex_unlock(&g_monitor.mutex);
  }
}

// Called by timer_insert_locked (timer_lock held): the monitor re-evaluates its wait.
static void monitor_note_timer(void) {
  if (__atomic_load_n(&g_monitor.started, __ATOMIC_ACQUIRE) == 0) return;
  mutex_lock(&g_monitor.mutex);
  g_monitor.dirty = 1;
  cond_signal(&g_monitor.cond);
  mutex_unlock(&g_monitor.mutex);
}

#if defined(_WIN32)
static DWORD WINAPI monitor_thread_entry(LPVOID argument) {
  (void)argument;
  monitor_thread_main();
  return 0;
}
#else
static void* monitor_thread_entry(void* argument) {
  (void)argument;
  monitor_thread_main();
  return NULL;
}
#endif

// Best effort: returns 0 when MUC_MONITOR=off or the thread cannot be created; timer
// expiry then stays carrier-driven (the pre-build-934 behaviour).
static int monitor_start(void) {
  const char* mode = getenv("MUC_MONITOR");
  if (mode != NULL && (strcmp(mode, "off") == 0 || strcmp(mode, "0") == 0 ||
                       strcmp(mode, "false") == 0)) {
    return 0;
  }
  uint64_t watchdog_ms = 1000;
  const char* wd = getenv("MUC_WATCHDOG_MS");
  if (wd != NULL) {
    char* end = NULL;
    const long parsed = strtol(wd, &end, 10);
    if (end != wd && parsed >= 0 && parsed <= 600000) watchdog_ms = (uint64_t)parsed;
  }
  uint64_t deadlock_ms = 1000;
  const char* dl = getenv("MUC_DEADLOCK_MS");
  if (dl != NULL) {
    char* end = NULL;
    const long parsed = strtol(dl, &end, 10);
    if (end != dl && parsed >= 0 && parsed <= 600000) deadlock_ms = (uint64_t)parsed;
  }
  memset(&g_monitor, 0, sizeof(g_monitor));
  if (!mutex_init(&g_monitor.mutex)) return 0;
  if (!cond_init(&g_monitor.cond)) {
    mutex_destroy(&g_monitor.mutex);
    return 0;
  }
  g_monitor.watchdog_threshold_ns = watchdog_ms * 1000ull * 1000ull;
  {
    uint64_t period = g_monitor.watchdog_threshold_ns / 4u;
    if (g_monitor.watchdog_threshold_ns != 0 && period < 10ull * 1000ull * 1000ull) {
      period = 10ull * 1000ull * 1000ull;
    }
    g_monitor.watchdog_period_ns = period;
  }
  g_monitor.deadlock_grace_ns = deadlock_ms * 1000ull * 1000ull;
  {
    uint64_t period = g_monitor.deadlock_grace_ns / 4u;
    if (g_monitor.deadlock_grace_ns != 0 && period < 10ull * 1000ull * 1000ull) {
      period = 10ull * 1000ull * 1000ull;
    }
    g_monitor.deadlock_period_ns = period;
  }
#if defined(_WIN32)
  g_monitor.thread = CreateThread(NULL, 0, monitor_thread_entry, NULL, 0, NULL);
  const int created = g_monitor.thread != NULL;
#else
  const int created = pthread_create(&g_monitor.thread, NULL, monitor_thread_entry, NULL) == 0;
#endif
  if (!created) {
    cond_destroy(&g_monitor.cond);
    mutex_destroy(&g_monitor.mutex);
    memset(&g_monitor, 0, sizeof(g_monitor));
    return 0;
  }
  __atomic_store_n(&g_monitor.started, 1, __ATOMIC_RELEASE);
  return 1;
}

static void monitor_shutdown(void) {
  if (__atomic_load_n(&g_monitor.started, __ATOMIC_ACQUIRE) == 0) return;
  mutex_lock(&g_monitor.mutex);
  g_monitor.stop = 1;
  cond_broadcast(&g_monitor.cond);
  mutex_unlock(&g_monitor.mutex);
  thread_join(&g_monitor.thread);
  cond_destroy(&g_monitor.cond);
  mutex_destroy(&g_monitor.mutex);
  __atomic_store_n(&g_monitor.started, 0, __ATOMIC_RELEASE);
  memset(&g_monitor, 0, sizeof(g_monitor));
}

size_t muc_rt_watchdog_report_count(void) {
  return __atomic_load_n(&g_monitor.report_count, __ATOMIC_RELAXED);
}

static void carrier_worker_run(MucCarrier* carrier) {
  tls_carrier = carrier;
  tls_current = NULL;
  tls_is_main_thread = 0;
#if !defined(_WIN32)
  install_task_signal_handler();
#endif
  muc_ctx_root_init(&carrier->root_context);

  for (;;) {
    // Timers and the next deadline are handled without holding the scheduler lock; their
    // own locks are taken inside in wait_lock -> timer_lock order.
    timer_advance(monotonic_now_ns());
    const uint64_t deadline_ns = timer_next_deadline();
    mutex_lock(&g_runtime.lock);
    if (g_runtime.shutting_down) {
      mutex_unlock(&g_runtime.lock);
      break;
    }
    MucTask* next = carrier_take_task_locked(carrier);
    if (next == NULL) {
      carrier->sleeping = 1;
      carrier->idle_next = g_runtime.idle_carriers;
      g_runtime.idle_carriers = carrier;
      carrier->in_idle_list = 1;
      if (deadline_ns != 0) {
        cond_wait_until(&carrier->cond, &g_runtime.lock, deadline_ns);
      } else {
        cond_wait(&carrier->cond, &g_runtime.lock);
      }
      carrier->sleeping = 0;
      idle_list_remove_locked(carrier);
      mutex_unlock(&g_runtime.lock);
      continue;
    }
    tls_current = next;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&carrier->root_context, &next->context);
    tls_current = NULL;
    MucTask* detached_done = after_task_switch(next);
    if (detached_done != NULL) dispose_detached_task(detached_done);
  }
}

static void main_stack_bounds(void** out_base, void** out_limit, void** out_deallocation) {
  *out_base = NULL;
  *out_limit = NULL;
  *out_deallocation = NULL;
#if defined(_WIN32)
  void* base = NULL;
  void* limit = NULL;
  void* deallocation = NULL;
  __asm__ volatile("movq %%gs:0x8, %0" : "=r"(base));
  __asm__ volatile("movq %%gs:0x10, %0" : "=r"(limit));
  __asm__ volatile("movq %%gs:0x1478, %0" : "=r"(deallocation));
  *out_base = base;
  *out_limit = limit;
  *out_deallocation = deallocation;
#elif defined(__APPLE__)
  void* base = pthread_get_stackaddr_np(pthread_self());
  const size_t size = pthread_get_stacksize_np(pthread_self());
  if (base != NULL && size != 0) {
    *out_limit = (void*)((char*)base - size);
    *out_base = base;
  }
#elif defined(__linux__)
  pthread_attr_t attr;
  if (pthread_getattr_np(pthread_self(), &attr) == 0) {
    void* address = NULL;
    size_t size = 0;
    if (pthread_attr_getstack(&attr, &address, &size) == 0 && address != NULL) {
      *out_limit = address;
      *out_base = (void*)((char*)address + size);
    }
    pthread_attr_destroy(&attr);
  }
#else
  (void)out_base;
  (void)out_limit;
  (void)out_deallocation;
#endif
}

#if defined(_WIN32)
typedef HRESULT(WINAPI* MucSetThreadDescriptionFn)(HANDLE, PCWSTR);
static void apply_thread_name(MucOsThread* handle) {
  if (handle->name == NULL || handle->name_len == 0) return;
  HMODULE module = GetModuleHandleA("kernelbase.dll");
  if (module == NULL) module = GetModuleHandleA("kernel32.dll");
  if (module == NULL) return;
  FARPROC proc = GetProcAddress(module, "SetThreadDescription");
  if (proc == NULL) return;
  MucSetThreadDescriptionFn set_name = NULL;
  memcpy(&set_name, &proc, sizeof(proc));
  const int wide_len =
      MultiByteToWideChar(CP_UTF8, 0, handle->name, (int)handle->name_len, NULL, 0);
  if (wide_len <= 0) return;
  // SetThreadDescription expects a NUL-terminated UTF-16 string, and MultiByteToWideChar
  // does not append one when the source length is explicit.
  wchar_t* wide = (wchar_t*)malloc(((size_t)wide_len + 1u) * sizeof(wchar_t));
  if (wide == NULL) return;
  const int written =
      MultiByteToWideChar(CP_UTF8, 0, handle->name, (int)handle->name_len, wide, wide_len);
  if (written > 0) {
    wide[written] = L'\0';
    (void)set_name(GetCurrentThread(), wide);
  }
  free(wide);
}
#else
static void apply_thread_name(MucOsThread* handle) {
  if (handle->name == NULL || handle->name_len == 0) return;
  char truncated[16];
  const size_t n = handle->name_len < 15 ? handle->name_len : 15;
  memcpy(truncated, handle->name, n);
  truncated[n] = '\0';
#if defined(__APPLE__)
  (void)pthread_setname_np(truncated);
#else
  (void)prctl(PR_SET_NAME, truncated, 0, 0, 0);
#endif
}
#endif

static void os_thread_main(MucOsThread* handle) {
  tls_carrier = NULL;
  tls_is_main_thread = 0;
#if defined(_WIN32)
  __atomic_store_n(&handle->os_thread_id, (uint64_t)GetCurrentThreadId(), __ATOMIC_RELEASE);
#else
  __atomic_store_n(&handle->os_thread_id, (uint64_t)(uintptr_t)pthread_self(),
                   __ATOMIC_RELEASE);
#endif
  apply_thread_name(handle);
#if !defined(_WIN32)
  install_task_signal_handler();
#endif
  MucTask* root = &handle->root_task;
  void* stack_base = NULL;
  void* stack_limit = NULL;
  void* stack_deallocation = NULL;
  main_stack_bounds(&stack_base, &stack_limit, &stack_deallocation);
  root->stack.stack_high = stack_base;
  root->stack.stack_low = stack_limit;
  if (stack_base != NULL && stack_limit != NULL &&
      (char*)stack_base > (char*)stack_limit) {
    root->stack.usable_bytes = (size_t)((char*)stack_base - (char*)stack_limit);
  }
  root->context.stack_base = stack_base;
  root->context.stack_limit = stack_limit;
  root->context.deallocation = stack_deallocation;
  root->state = MUC_TASK_RUNNING;
  root->running_on = NULL;
  root->thread_root = 1;
  tls_current = root;
  handle->entry(handle->argument);
  if (handle->argument_release != NULL) handle->argument_release(handle->argument);
  mutex_lock(&g_runtime.lock);
  root->state = MUC_TASK_DONE;
  // A thread-root finish word has no waiters (thread joins wait on handle->finished).
  __atomic_store_n(&root->finish_word, 1u, __ATOMIC_RELEASE);
  if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
  if (handle->entry != blocking_worker_main && g_runtime.thread_roots_live > 0) {
    g_runtime.thread_roots_live -= 1;
  }
  __atomic_store_n(&handle->finished, 1u, __ATOMIC_RELEASE);
  const int detached = __atomic_load_n(&handle->detached, __ATOMIC_ACQUIRE) != 0u;
  mutex_unlock(&g_runtime.lock);
  tls_current = NULL;
  if (detached) {
    // A detached thread has no join receiver: release its boundary exception record here
    // instead of leaking the payload (the drop hook runs outside the scheduler lock).
    if (root->exception_present) {
      release_exception_record(root->exception_payload, root->exception_drop);
    }
#if defined(_WIN32)
    CloseHandle(handle->thread);
#endif
    free(handle->name);
    free(handle);
    return;
  }
  muc_rt_wake32(&handle->finished, -1);
}

#if defined(_WIN32)
static DWORD WINAPI os_thread_entry(LPVOID argument) {
  os_thread_main((MucOsThread*)argument);
  return 0;
}
static int os_thread_create(MucThread* thread, MucOsThread* handle) {
  // Without STACK_SIZE_PARAM_IS_A_RESERVATION, CreateThread treats dwStackSize as the
  // initial commit and the stack still grows to the PE SizeOfStackReserve (2 MB), so the
  // requested size had no observable effect. The flag makes it the reserve size, matching
  // pthread_attr_setstacksize on POSIX.
  DWORD flags = 0;
#if defined(STACK_SIZE_PARAM_IS_A_RESERVATION)
  if (handle->stack_size > 0) flags = STACK_SIZE_PARAM_IS_A_RESERVATION;
#endif
  *thread = CreateThread(NULL, (SIZE_T)handle->stack_size, os_thread_entry, handle, flags,
                         NULL);
  return *thread != NULL;
}
#else
static void* os_thread_entry(void* argument) {
  os_thread_main((MucOsThread*)argument);
  return NULL;
}
static int os_thread_create(MucThread* thread, MucOsThread* handle) {
  pthread_attr_t attr;
  if (pthread_attr_init(&attr) != 0) return 0;
  int ok = 1;
  if (handle->stack_size > 0) {
    size_t requested = handle->stack_size;
    const size_t page = platform_page_size();
#if defined(PTHREAD_STACK_MIN)
    // glibc aarch64 requires at least 128 KiB; smaller requests would fail EINVAL.
    if (requested < (size_t)PTHREAD_STACK_MIN) requested = (size_t)PTHREAD_STACK_MIN;
#endif
    if (page != 0) {
      if (requested > SIZE_MAX - page) {
        ok = 0;
      } else {
        requested = (requested + page - 1u) / page * page;
      }
    }
    if (ok && pthread_attr_setstacksize(&attr, requested) != 0) ok = 0;
  }
  if (ok) ok = pthread_create(thread, &attr, os_thread_entry, handle) == 0;
  pthread_attr_destroy(&attr);
  return ok;
}
#endif

void* muc_rt_thread_spawn(MucThreadEntry entry, void* argument, void (*release)(void*)) {
  if (entry == NULL) return NULL;
  if (!g_runtime.initialized) {
    if (muc_task_runtime_init() != MUC_TASK_OK) return NULL;
  }
  MucOsThread* handle = (MucOsThread*)calloc(1, sizeof(*handle));
  char* const pending_name = tls_thread_spawn_options.name;
  const size_t pending_name_len = tls_thread_spawn_options.name_len;
  const size_t pending_stack_size = tls_thread_spawn_options.stack_size;
  tls_thread_spawn_options.name = NULL;
  tls_thread_spawn_options.name_len = 0;
  tls_thread_spawn_options.stack_size = 0;
  if (handle == NULL) {
    free(pending_name);
    return NULL;
  }
  handle->entry = entry;
  handle->argument = argument;
  handle->argument_release = release;
  handle->name = pending_name;
  handle->name_len = pending_name_len;
  handle->stack_size = pending_stack_size;
  handle->root_task.state = MUC_TASK_RUNNING;
  handle->root_task.thread_root = 1;
  const int user_thread_root = entry != blocking_worker_main;
  mutex_lock(&g_runtime.lock);
  handle->root_task.id = g_runtime.next_task_id++;
  ++g_runtime.live_tasks;
  if (user_thread_root) g_runtime.thread_roots_live += 1;
  mutex_unlock(&g_runtime.lock);
  if (!os_thread_create(&handle->thread, handle)) {
    mutex_lock(&g_runtime.lock);
    if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
    if (user_thread_root && g_runtime.thread_roots_live > 0) g_runtime.thread_roots_live -= 1;
    mutex_unlock(&g_runtime.lock);
    free(handle->name);
    free(handle);
    return NULL;
  }
  // Publish the OS thread id before the handle escapes: the child may not have run yet,
  // and Thread::id() must be valid as soon as spawn returns. The child stores the same
  // value again from os_thread_main.
#if defined(_WIN32)
  __atomic_store_n(&handle->os_thread_id, (uint64_t)GetThreadId(handle->thread),
                   __ATOMIC_RELEASE);
#else
  __atomic_store_n(&handle->os_thread_id, (uint64_t)(uintptr_t)handle->thread,
                   __ATOMIC_RELEASE);
#endif
  return handle;
}

void muc_rt_thread_detach(void* handle_ptr) {
  if (handle_ptr == NULL) return;
  MucOsThread* handle = (MucOsThread*)handle_ptr;
  mutex_lock(&g_runtime.lock);
  if (handle->detached) {
    mutex_unlock(&g_runtime.lock);
    return;
  }
  __atomic_store_n(&handle->detached, 1u, __ATOMIC_RELEASE);
  const int finished = __atomic_load_n(&handle->finished, __ATOMIC_ACQUIRE) != 0u;
#if !defined(_WIN32)
  if (!finished) {
    (void)pthread_detach(handle->thread);
  }
#endif
  mutex_unlock(&g_runtime.lock);
  if (finished) {
    // The thread already passed its detached check: join it (to close the OS handle and
    // wait for its exit) and release the record here. Its boundary exception has no
    // receiver, so release the payload instead of leaking it.
    thread_join(&handle->thread);
    MucTask* root = &handle->root_task;
    if (root->exception_present) {
      release_exception_record(root->exception_payload, root->exception_drop);
      root->exception_present = 0;
    }
    free(handle->name);
    free(handle);
  }
}

uint64_t muc_rt_thread_id_of(void* handle_ptr) {
  if (handle_ptr == NULL) return 0;
  MucOsThread* handle = (MucOsThread*)handle_ptr;
  return __atomic_load_n(&handle->os_thread_id, __ATOMIC_ACQUIRE);
}

MucTaskStatus muc_rt_thread_join(void* handle_ptr, const void** out_type,
                                 void** out_payload, void (**out_drop)(void*)) {
  if (out_type != NULL) *out_type = NULL;
  if (out_payload != NULL) *out_payload = NULL;
  if (out_drop != NULL) *out_drop = NULL;
  if (handle_ptr == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  MucOsThread* handle = (MucOsThread*)handle_ptr;
  if (tls_current != NULL && tls_current == &handle->root_task) {
    return MUC_TASK_ERR_BUSY;
  }
  // Wait through the address wait table so a joining task/root task parks instead of
  // losing a carrier while the target thread (and any tasks it spawned) still run.
  while (__atomic_load_n(&handle->finished, __ATOMIC_ACQUIRE) == 0u) {
    if (muc_rt_wait32(&handle->finished, 0u, -1) != MUC_WAIT_OK) break;
  }
  // A cancelled (or invalid) wait must not fall back to the OS join: that would block the
  // carrier and consume a still-running handle. Leave ownership with the caller and report
  // busy so it can retry later.
  if (__atomic_load_n(&handle->finished, __ATOMIC_ACQUIRE) == 0u) return MUC_TASK_ERR_BUSY;
  thread_join(&handle->thread);
  MucTask* root = &handle->root_task;
  if (root->exception_present) {
    const void* descriptor = root->exception_type;
    void* payload = root->exception_payload;
    void (*drop)(void*) = root->exception_drop;
    root->exception_present = 0;
    root->exception_type = NULL;
    root->exception_payload = NULL;
    root->exception_drop = NULL;
    if (out_type != NULL) *out_type = descriptor;
    if (out_drop != NULL) *out_drop = drop;
    if (out_payload != NULL) {
      *out_payload = payload;
    } else {
      // No receiver: release the record instead of leaking its payload.
      release_exception_record(payload, drop);
    }
  }
  free(handle);
  return MUC_TASK_OK;
}

int muc_rt_thread_is_finished(void* handle_ptr) {
  if (handle_ptr == NULL) return 1;
  MucOsThread* handle = (MucOsThread*)handle_ptr;
  return __atomic_load_n(&handle->finished, __ATOMIC_ACQUIRE) != 0u;
}

uint64_t muc_rt_thread_current_id(void) {
#if defined(_WIN32)
  return (uint64_t)GetCurrentThreadId();
#else
  return (uint64_t)(uintptr_t)pthread_self();
#endif
}

// ---- Blocking offload pool (stage A5) ----
// (MucBlockingJob / MucBlockingWorkerNode / MucBlockingPool / g_blocking are declared
// above the runtime monitor so the deadlock watchdog can sample the pool counters.)

// Caller holds g_runtime.lock (init order: runtime lock, then g_blocking.lock).
static int blocking_pool_ensure_init_locked(void) {
  if (g_blocking.initialized) return 1;
  if (!mutex_init(&g_blocking.lock)) return 0;
  if (!cond_init(&g_blocking.cond)) {
    mutex_destroy(&g_blocking.lock);
    return 0;
  }
  size_t max_workers = 64;
  const char* configured = getenv("MUC_BLOCKING_THREADS");
  if (configured != NULL) {
    char* end = NULL;
    const long parsed = strtol(configured, &end, 10);
    if (end != configured && parsed > 0 && parsed <= 1024) {
      max_workers = (size_t)parsed;
    }
  }
  g_blocking.max_workers = max_workers;
  g_blocking.initialized = 1;
  return 1;
}

static void blocking_worker_main(void* argument) {
  (void)argument;
  for (;;) {
    mutex_lock(&g_blocking.lock);
    while (g_blocking.head == NULL && !g_blocking.shutdown) {
      g_blocking.idle_workers += 1;
      cond_wait(&g_blocking.cond, &g_blocking.lock);
      g_blocking.idle_workers -= 1;
    }
    if (g_blocking.head == NULL) {  // shutdown and queue drained
      mutex_unlock(&g_blocking.lock);
      return;
    }
    MucBlockingJob* job = g_blocking.head;
    g_blocking.head = job->next;
    if (g_blocking.head == NULL) g_blocking.tail = NULL;
    g_blocking.queue_length -= 1;
    g_blocking.active_jobs += 1;
    mutex_unlock(&g_blocking.lock);
    // Each blocking job is an independent execution context: do not let per-context state
    // from the previous job leak through the reused worker root task (task-local slot,
    // cancel/finish flags, lock depth, preemption bookkeeping, stale exception record).
    {
      MucTask* worker_root = current_task_tls();
      if (worker_root != NULL) {
        worker_root->local = NULL;
        worker_root->lock_depth = 0;
        worker_root->slice_start_ns = 0;
        worker_root->poll_ticks = 0;
        worker_root->cancel_flag = 0;
        worker_root->finish_word = 0;
        worker_root->exception_present = 0;
        worker_root->exception_type = NULL;
        worker_root->exception_payload = NULL;
        worker_root->exception_drop = NULL;
        memset(&worker_root->exc, 0, sizeof(worker_root->exc));
      }
    }
    job->entry(job->argument);
    // The compiler-generated boundary wrapper captured any uncaught exception into the
    // worker root task's record. Move it to a tracked job's outcome; an untracked job has
    // nowhere to deliver it, so release it (a stale record must never leak into the next
    // job handled by this worker).
    {
      MucTask* worker_root = current_task_tls();
      if (worker_root != NULL && worker_root->exception_present) {
        if (job->tracked) {
          job->has_exception = 1;
          job->exception_type = worker_root->exception_type;
          job->exception_payload = worker_root->exception_payload;
          job->exception_drop = worker_root->exception_drop;
        } else {
          release_exception_record(worker_root->exception_payload,
                                   worker_root->exception_drop);
        }
        worker_root->exception_present = 0;
        worker_root->exception_type = NULL;
        worker_root->exception_payload = NULL;
        worker_root->exception_drop = NULL;
      }
    }
    if (job->release != NULL) job->release(job->argument);
    mutex_lock(&g_blocking.lock);
    if (g_blocking.active_jobs > 0) g_blocking.active_jobs -= 1;
    mutex_unlock(&g_blocking.lock);
    if (!job->tracked) {
      free(job);
      continue;
    }
    // Completion handshake with muc_task_blocking_detach under the scheduler lock (who
    // frees the job). The finish-word wake runs outside the scheduler lock: wake32_locked
    // takes wait_lock (and nests timer_lock / the scheduler lock in the documented order).
    int worker_frees = 0;
    mutex_lock(&g_runtime.lock);
    __atomic_store_n(&job->finished, 1u, __ATOMIC_RELEASE);
    worker_frees = __atomic_load_n(&job->detached, __ATOMIC_ACQUIRE) != 0u;
    mutex_unlock(&g_runtime.lock);
    if (worker_frees) {
      if (job->has_exception) {
        release_exception_record(job->exception_payload, job->exception_drop);
      }
      free(job);
      continue;
    }
    // A racing detach may free the job before this call; wake32 only uses the address value
    // (it never dereferences it), and a detached job has no waiters anyway.
    muc_rt_wake32(&job->finished, -1);
  }
}

static MucBlockingJob* blocking_submit(MucBlockingEntry entry, void* argument,
                                       void (*release)(void*), int tracked,
                                       MucTaskStatus* out_status) {
  if (out_status != NULL) *out_status = MUC_TASK_OK;
  if (entry == NULL) {
    if (out_status != NULL) *out_status = MUC_TASK_ERR_INVALID_ARGUMENT;
    return NULL;
  }
  if (!g_runtime.initialized) {
    const MucTaskStatus status = muc_task_runtime_init();
    if (status != MUC_TASK_OK) {
      if (out_status != NULL) *out_status = status;
      return NULL;
    }
  }
  mutex_lock(&g_runtime.lock);
  const int ready = blocking_pool_ensure_init_locked();
  mutex_unlock(&g_runtime.lock);
  if (!ready) {
    if (out_status != NULL) *out_status = MUC_TASK_ERR_OUT_OF_MEMORY;
    return NULL;
  }

  MucBlockingJob* job = (MucBlockingJob*)calloc(1, sizeof(*job));
  if (job == NULL) {
    if (out_status != NULL) *out_status = MUC_TASK_ERR_OUT_OF_MEMORY;
    return NULL;
  }
  job->entry = entry;
  job->argument = argument;
  job->release = release;
  job->tracked = tracked;

  int spawn_worker = 0;
  MucBlockingWorkerNode* node = NULL;
  mutex_lock(&g_blocking.lock);
  if (g_blocking.shutdown) {
    mutex_unlock(&g_blocking.lock);
    free(job);
    if (out_status != NULL) *out_status = MUC_TASK_ERR_BUSY;
    return NULL;
  }
  if (g_blocking.tail == NULL) {
    g_blocking.head = job;
  } else {
    g_blocking.tail->next = job;
  }
  g_blocking.tail = job;
  g_blocking.queue_length += 1;
  // Wake a sleeping worker for the queued job, then grow the pool only when the queued
  // jobs outnumber the workers still waiting to pick one up. Comparing against the queue
  // (not just idle_workers == 0) covers the window where a sleeping worker has been
  // signaled for an earlier job but has not dequeued it yet.
  if (g_blocking.idle_workers > 0) cond_signal(&g_blocking.cond);
  if (g_blocking.queue_length > g_blocking.idle_workers &&
      g_blocking.worker_count < g_blocking.max_workers) {
    node = (MucBlockingWorkerNode*)malloc(sizeof(*node));
    if (node != NULL) {
      g_blocking.worker_count += 1;
      spawn_worker = 1;
    }
  }
  mutex_unlock(&g_blocking.lock);

  if (spawn_worker) {
    void* handle = muc_rt_thread_spawn(blocking_worker_main, NULL, NULL);
    if (handle == NULL) {
      // Could not start a worker: undo the reservation. If no worker exists at all the
      // queued job would never run, so take it back and report out-of-memory.
      int abandoned = 0;
      mutex_lock(&g_blocking.lock);
      g_blocking.worker_count -= 1;
      if (g_blocking.worker_count == 0 && g_blocking.head == job) {
        g_blocking.head = job->next;
        if (g_blocking.head == NULL) g_blocking.tail = NULL;
        g_blocking.queue_length -= 1;
        abandoned = 1;
      }
      if (g_blocking.idle_workers > 0) cond_signal(&g_blocking.cond);
      mutex_unlock(&g_blocking.lock);
      free(node);
      if (abandoned) {
        free(job);
        if (out_status != NULL) *out_status = MUC_TASK_ERR_OUT_OF_MEMORY;
        return NULL;
      }
      return job;  // another live worker will drain the queue
    }
    node->thread_handle = handle;
    mutex_lock(&g_blocking.lock);
    node->next = g_blocking.workers;
    g_blocking.workers = node;
    mutex_unlock(&g_blocking.lock);
  }
  return job;
}

MucTaskStatus muc_task_blocking_spawn(MucBlockingEntry entry, void* argument,
                                      void (*release)(void*)) {
  MucTaskStatus status = MUC_TASK_OK;
  (void)blocking_submit(entry, argument, release, 0, &status);
  return status;
}

void* muc_task_blocking_spawn_handle(MucBlockingEntry entry, void* argument,
                                     void (*release)(void*)) {
  MucTaskStatus status = MUC_TASK_OK;
  return blocking_submit(entry, argument, release, 1, &status);
}

MucTaskStatus muc_task_blocking_join(void* job_ptr, MucTaskException* out_exception) {
  if (out_exception != NULL) {
    out_exception->type_descriptor = NULL;
    out_exception->payload = NULL;
    out_exception->drop = NULL;
  }
  if (job_ptr == NULL || !g_runtime.initialized) return MUC_TASK_ERR_INVALID_ARGUMENT;
  MucBlockingJob* job = (MucBlockingJob*)job_ptr;
  // The worker publishes `finished` and wakes its wait32 waiters.
  while (__atomic_load_n(&job->finished, __ATOMIC_ACQUIRE) == 0u) {
    // A cancelled (or invalid) wait must not spin: leave the job owned and report busy.
    if (muc_rt_wait32(&job->finished, 0u, -1) != MUC_WAIT_OK) break;
  }
  if (__atomic_load_n(&job->finished, __ATOMIC_ACQUIRE) == 0u) return MUC_TASK_ERR_BUSY;
  if (job->has_exception) {
    if (out_exception != NULL) {
      out_exception->type_descriptor = job->exception_type;
      out_exception->payload = job->exception_payload;
      out_exception->drop = job->exception_drop;
    } else {
      release_exception_record(job->exception_payload, job->exception_drop);
    }
    job->has_exception = 0;
  }
  free(job);
  return MUC_TASK_OK;
}

int muc_task_blocking_is_finished(void* job_ptr) {
  if (job_ptr == NULL) return 1;
  MucBlockingJob* job = (MucBlockingJob*)job_ptr;
  return __atomic_load_n(&job->finished, __ATOMIC_ACQUIRE) != 0u;
}

const uint32_t* muc_task_blocking_finish_word(void* job_ptr) {
  if (job_ptr == NULL) return NULL;
  return &((MucBlockingJob*)job_ptr)->finished;
}

void muc_task_blocking_detach(void* job_ptr) {
  if (job_ptr == NULL || !g_runtime.initialized) return;
  MucBlockingJob* job = (MucBlockingJob*)job_ptr;
  int free_now = 0;
  mutex_lock(&g_runtime.lock);
  if (__atomic_load_n(&job->detached, __ATOMIC_ACQUIRE) == 0u) {
    if (__atomic_load_n(&job->finished, __ATOMIC_ACQUIRE) != 0u) {
      free_now = 1;
    } else {
      __atomic_store_n(&job->detached, 1u, __ATOMIC_RELEASE);
    }
  }
  mutex_unlock(&g_runtime.lock);
  if (free_now) {
    if (job->has_exception) {
      release_exception_record(job->exception_payload, job->exception_drop);
    }
    free(job);
  }
}

// Stops all pool workers and releases queued jobs. Called at the start of runtime shutdown
// before the unjoined-task validation so worker root tasks are no longer counted live.
static void blocking_pool_shutdown(void) {
  if (!g_blocking.initialized) return;
  mutex_lock(&g_blocking.lock);
  g_blocking.shutdown = 1;
  cond_broadcast(&g_blocking.cond);
  mutex_unlock(&g_blocking.lock);
  MucBlockingWorkerNode* node = g_blocking.workers;
  g_blocking.workers = NULL;
  while (node != NULL) {
    MucBlockingWorkerNode* next = node->next;
    if (node->thread_handle != NULL) {
      (void)muc_rt_thread_join(node->thread_handle, NULL, NULL, NULL);
    }
    free(node);
    node = next;
  }
  // Jobs that never started (runtime shutting down) release their argument and storage.
  MucBlockingJob* job = g_blocking.head;
  while (job != NULL) {
    MucBlockingJob* next = job->next;
    if (job->release != NULL) job->release(job->argument);
    free(job);
    job = next;
  }
  mutex_destroy(&g_blocking.lock);
  cond_destroy(&g_blocking.cond);
  memset(&g_blocking, 0, sizeof(g_blocking));
}

size_t muc_rt_hardware_concurrency(void) { return hardware_carrier_count(); }

void muc_rt_task_terminate(void) {
  runtime_abort("handle destroyed without join");
}

// Carrier-0 dispatcher: entered the first time the root task blocks; the root task runs
// on the main OS stack while this dispatcher loop runs on a separate stack prepared in
// `muc_task_runtime_init_config`. The root task stays pinned to carrier 0.
static void carrier0_dispatch_entry(void) {
  MucCarrier* carrier = &g_runtime.carriers[0];
  MucTask* root = &g_runtime.root_task;
  tls_carrier = carrier;
  tls_current = NULL;
  mutex_lock(&g_runtime.lock);
  if (root->running_on != NULL) {
    root->running_on = NULL;
    carrier->current_task = NULL;
    carrier->dispatch_ns = 0;
    if (g_runtime.running_tasks > 0) --g_runtime.running_tasks;
  }
  mutex_unlock(&g_runtime.lock);
  for (;;) {
    timer_advance(monotonic_now_ns());
    const uint64_t deadline_ns = timer_next_deadline();
    mutex_lock(&g_runtime.lock);
    if (g_runtime.shutting_down) {
      mutex_unlock(&g_runtime.lock);
      runtime_abort("carrier 0 dispatcher stopped unexpectedly");
    }
    MucTask* next = carrier_take_task_locked(carrier);
    if (next == NULL && root->state == MUC_TASK_READY) {
      root->state = MUC_TASK_RUNNING;
      root->running_on = carrier;
      root->slice_start_ns = 0;
      root->poll_ticks = 0;
      ++g_runtime.running_tasks;
      carrier->current_task = root;
      carrier->dispatch_ns = monotonic_now_ns();
      carrier->stall_reported = 0;
      g_runtime.activity_epoch += 1;
      next = root;
    }
    if (next == NULL) {
      carrier->sleeping = 1;
      carrier->idle_next = g_runtime.idle_carriers;
      g_runtime.idle_carriers = carrier;
      carrier->in_idle_list = 1;
      if (deadline_ns != 0) {
        cond_wait_until(&carrier->cond, &g_runtime.lock, deadline_ns);
      } else {
        cond_wait(&carrier->cond, &g_runtime.lock);
      }
      carrier->sleeping = 0;
      idle_list_remove_locked(carrier);
      mutex_unlock(&g_runtime.lock);
      continue;
    }
    tls_current = next;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&carrier->root_context, &next->context);
    tls_current = NULL;
    MucTask* detached_done = after_task_switch(next);
    if (detached_done != NULL) dispose_detached_task(detached_done);
  }
}

// Destroys the runtime lock chain (reverse acquisition order).
static void runtime_locks_destroy(void) {
  mutex_destroy(&g_runtime.timer_lock);
  mutex_destroy(&g_runtime.wait_lock);
  mutex_destroy(&g_runtime.lock);
}

MucTaskStatus muc_task_runtime_init_config(const MucTaskConfig* config) {
  if (g_runtime.initialized) return MUC_TASK_OK;
  MucTaskConfig resolved = {0, 0};
  if (config != NULL) resolved = *config;
  if (resolved.default_stack_bytes != 0 &&
      (resolved.default_stack_bytes < MUC_TASK_MIN_STACK_BYTES ||
       resolved.default_stack_bytes > MUC_TASK_MAX_STACK_BYTES)) {
    return MUC_TASK_ERR_STACK_SIZE;
  }
  if (resolved.carrier_count > MUC_TASK_CPUS_MAX) {
    return MUC_TASK_ERR_INVALID_ARGUMENT;
  }
  memset(&g_runtime, 0, sizeof(g_runtime));
#if defined(_WIN32)
  init_wait_address_api();
#endif
  // Cooperative safepoint preemption: a running task is asked to yield once its time
  // slice (default 10 ms) is exhausted; MUC_PREEMPT=off/0/false selects deterministic
  // non-preemptive scheduling.
  g_runtime.preempt_quantum_ns = 10ull * 1000ull * 1000ull;
  {
    const char* preempt = getenv("MUC_PREEMPT");
    if (preempt != NULL && (strcmp(preempt, "off") == 0 || strcmp(preempt, "0") == 0 ||
                            strcmp(preempt, "false") == 0)) {
      g_runtime.preempt_quantum_ns = 0;
    }
  }
  if (!mutex_init(&g_runtime.lock)) return MUC_TASK_ERR_OUT_OF_MEMORY;
  if (!mutex_init(&g_runtime.wait_lock)) {
    mutex_destroy(&g_runtime.lock);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
  if (!mutex_init(&g_runtime.timer_lock)) {
    mutex_destroy(&g_runtime.wait_lock);
    mutex_destroy(&g_runtime.lock);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
  const size_t carrier_count = resolved.carrier_count == 0
                                   ? hardware_carrier_count()
                                   : resolved.carrier_count;
  g_runtime.carriers =
      (MucCarrier*)calloc(carrier_count, sizeof(MucCarrier));
  if (g_runtime.carriers == NULL) {
    runtime_locks_destroy();
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
  g_runtime.carrier_count = carrier_count;
  g_runtime.next_task_id = 2;
  g_runtime.activity_epoch = 1;
  g_runtime.root_task_id = 1;
  g_runtime.default_stack_bytes =
      resolved.default_stack_bytes == 0 ? MUC_TASK_DEFAULT_STACK_BYTES
                                        : resolved.default_stack_bytes;
  // Wait-table buckets scale with the carrier count: next power of two >= carriers * 4,
  // clamped to [64, 1024].
  {
    size_t buckets = MUC_WAIT_BUCKETS;
    while (buckets < carrier_count * 4u && buckets < 1024u) buckets <<= 1;
    g_runtime.wait_bucket_mask = buckets - 1u;
    g_runtime.wait_buckets = (MucWaitLink**)calloc(buckets, sizeof(MucWaitLink*));
    g_runtime.wait_bucket_tails = (MucWaitLink**)calloc(buckets, sizeof(MucWaitLink*));
    if (g_runtime.wait_buckets == NULL || g_runtime.wait_bucket_tails == NULL) {
      free(g_runtime.wait_buckets);
      free(g_runtime.wait_bucket_tails);
      runtime_locks_destroy();
      free(g_runtime.carriers);
      memset(&g_runtime, 0, sizeof(g_runtime));
      return MUC_TASK_ERR_OUT_OF_MEMORY;
    }
  }
  for (size_t i = 0; i < carrier_count; ++i) {
    g_runtime.carriers[i].index = i;
    if (!cond_init(&g_runtime.carriers[i].cond)) {
      for (size_t j = 0; j < i; ++j) cond_destroy(&g_runtime.carriers[j].cond);
      free(g_runtime.wait_buckets);
      free(g_runtime.wait_bucket_tails);
      runtime_locks_destroy();
      free(g_runtime.carriers);
      memset(&g_runtime, 0, sizeof(g_runtime));
      return MUC_TASK_ERR_OUT_OF_MEMORY;
    }
  }
  {
    void* stack_base = NULL;
    void* stack_limit = NULL;
    void* stack_deallocation = NULL;
    main_stack_bounds(&stack_base, &stack_limit, &stack_deallocation);
    MucTask* root = &g_runtime.root_task;
    root->id = 1;
    root->state = MUC_TASK_RUNNING;
    root->running_on = &g_runtime.carriers[0];
    g_runtime.carriers[0].current_task = root;
    g_runtime.carriers[0].dispatch_ns = monotonic_now_ns();
    root->stack.stack_low = stack_limit;
    root->stack.stack_high = stack_base;
    if (stack_base != NULL && stack_limit != NULL) {
      root->stack.usable_bytes = (size_t)((char*)stack_base - (char*)stack_limit);
    }
    root->context.stack_base = stack_base;
    root->context.stack_limit = stack_limit;
    root->context.deallocation = stack_deallocation;
    root->context.sp = NULL;
    root->local = g_preinit_local;
    g_preinit_local = NULL;
    root->exc = tls_exc_fallback;
    memset(&tls_exc_fallback, 0, sizeof(tls_exc_fallback));
  }
  {
    MucStack dispatch;
    memset(&dispatch, 0, sizeof(dispatch));
    const MucTaskStatus dispatch_status =
        stack_alloc(MUC_TASK_DISPATCH_STACK_BYTES, &dispatch);
    if (dispatch_status != MUC_TASK_OK) {
      for (size_t i = 0; i < g_runtime.carrier_count; ++i) {
        cond_destroy(&g_runtime.carriers[i].cond);
      }
      free(g_runtime.wait_buckets);
      free(g_runtime.wait_bucket_tails);
      runtime_locks_destroy();
      free(g_runtime.carriers);
      memset(&g_runtime, 0, sizeof(g_runtime));
      return dispatch_status;
    }
    g_runtime.root_dispatch_stack = dispatch;
    muc_ctx_prepare(&g_runtime.carriers[0].root_context, dispatch.stack_high,
                    dispatch.stack_high, dispatch.stack_low, dispatch.reserve_base,
                    carrier0_dispatch_entry);
  }
  tls_carrier = &g_runtime.carriers[0];
  tls_current = &g_runtime.root_task;
  tls_is_main_thread = 1;
  g_runtime.running_tasks = 1;
  g_runtime.initialized = 1;
#if defined(_WIN32)
  g_runtime.stack_guard_handler =
      AddVectoredExceptionHandler(1, task_stack_guard_handler);
#else
  install_task_signal_handler();
#endif

  for (size_t i = 1; i < carrier_count; ++i) {
    if (!thread_create(&g_runtime.carriers[i].thread, &g_runtime.carriers[i])) {
      mutex_lock(&g_runtime.lock);
      g_runtime.shutting_down = 1;
      wake_all_carriers_locked();
      mutex_unlock(&g_runtime.lock);
      for (size_t j = 1; j < i; ++j) {
        thread_join(&g_runtime.carriers[j].thread);
      }
      stack_pools_clear();
      stack_destroy(&g_runtime.root_dispatch_stack);
      for (size_t j = 0; j < g_runtime.carrier_count; ++j) {
        cond_destroy(&g_runtime.carriers[j].cond);
      }
      free(g_runtime.wait_buckets);
      free(g_runtime.wait_bucket_tails);
      runtime_locks_destroy();
      free(g_runtime.carriers);
      memset(&g_runtime, 0, sizeof(g_runtime));
      tls_carrier = NULL;
      tls_current = NULL;
      tls_is_main_thread = 0;
      return MUC_TASK_ERR_OUT_OF_MEMORY;
    }
    g_runtime.carriers[i].thread_started = 1;
  }
  // Runtime monitor (timer service + carrier watchdog): best effort; without it timers
  // stay carrier-driven as before.
  (void)monitor_start();
  return MUC_TASK_OK;
}

MucTaskStatus muc_task_runtime_init(void) {
  return muc_task_runtime_init_config(NULL);
}

void muc_task_runtime_shutdown(void) {
  if (!g_runtime.initialized) return;
  MucTask* current = current_task_tls();
  if (!is_main_thread_tls() ||
      (current != NULL && current != &g_runtime.root_task)) {
    runtime_abort("runtime shutdown must be called from the main context");
  }
  monitor_shutdown();
  blocking_pool_shutdown();
  reactor_shutdown();
  mutex_lock(&g_runtime.lock);
  size_t active_running = g_runtime.running_tasks;
  if (g_runtime.root_task.running_on != NULL &&
      g_runtime.root_task.state == MUC_TASK_RUNNING && active_running > 0) {
    --active_running;  // the root task calling shutdown
  }
  if (g_runtime.live_tasks != 0 || ready_task_count_locked() != 0 ||
      active_running != 0) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("shutdown called with unjoined tasks");
  }
  g_runtime.shutting_down = 1;
  wake_all_carriers_locked();
  mutex_unlock(&g_runtime.lock);
  for (size_t i = 1; i < g_runtime.carrier_count; ++i) {
    if (g_runtime.carriers[i].thread_started) {
      thread_join(&g_runtime.carriers[i].thread);
      g_runtime.carriers[i].thread_started = 0;
    }
  }
  stack_pools_clear();
  if (g_runtime.root_dispatch_stack.reserve_base != NULL) {
    stack_destroy(&g_runtime.root_dispatch_stack);
  }
#if defined(_WIN32)
  if (g_runtime.stack_guard_handler != NULL) {
    RemoveVectoredExceptionHandler(g_runtime.stack_guard_handler);
    g_runtime.stack_guard_handler = NULL;
  }
#endif
  for (size_t i = 0; i < g_runtime.carrier_count; ++i) {
    cond_destroy(&g_runtime.carriers[i].cond);
  }
  free(g_runtime.wait_buckets);
  free(g_runtime.wait_bucket_tails);
  runtime_locks_destroy();
  free(g_runtime.carriers);
  memset(&g_runtime, 0, sizeof(g_runtime));
  tls_carrier = NULL;
  tls_current = NULL;
  tls_is_main_thread = 0;
}

int muc_task_runtime_is_initialized(void) { return g_runtime.initialized; }

static MucTaskStatus spawn_task(MucTaskEntry entry, void* argument,
                                void (*release)(void*), size_t stack_bytes,
                                MucTask** out_task) {
  if (out_task != NULL) *out_task = NULL;
  if (entry == NULL || out_task == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (!g_runtime.initialized) {
    const MucTaskStatus status = muc_task_runtime_init();
    if (status != MUC_TASK_OK) return status;
  }
  size_t requested = stack_bytes;
  if (requested == 0) requested = g_runtime.default_stack_bytes;
  if (requested < MUC_TASK_MIN_STACK_BYTES || requested > MUC_TASK_MAX_STACK_BYTES) {
    return MUC_TASK_ERR_STACK_SIZE;
  }
  MucStack stack;
  memset(&stack, 0, sizeof(stack));
  const MucTaskStatus stack_status = stack_alloc(requested, &stack);
  if (stack_status != MUC_TASK_OK) return stack_status;

  MucTask* task = (MucTask*)calloc(1, sizeof(MucTask));
  if (task == NULL) {
    stack_free(&stack);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
  task->stack = stack;
  task->entry = entry;
  task->argument = argument;
  task->argument_release = release;
  task->state = MUC_TASK_READY;
  memset(&task->context, 0, sizeof(task->context));
  muc_ctx_prepare(&task->context, task->stack.stack_high, task->stack.stack_high,
                  task->stack.stack_low, task->stack.reserve_base, muc_task_trampoline);

  mutex_lock(&g_runtime.lock);
  task->id = g_runtime.next_task_id++;
  ++g_runtime.live_tasks;
  live_task_link_locked(task);
  enqueue_task_locked(task);
  mutex_unlock(&g_runtime.lock);
  *out_task = task;
  return MUC_TASK_OK;
}

MucTaskStatus muc_task_spawn(MucTaskEntry entry, void* argument, size_t stack_bytes,
                             MucTask** out_task) {
  return spawn_task(entry, argument, NULL, stack_bytes, out_task);
}

MucTaskStatus muc_task_spawn_release(MucTaskEntry entry, void* argument,
                                     void (*release)(void*), size_t stack_bytes,
                                     MucTask** out_task) {
  return spawn_task(entry, argument, release, stack_bytes, out_task);
}

struct MucTaskList {
  MucTask** tasks;
  size_t count;
  size_t capacity;
};

MucTaskStatus muc_task_list_create(MucTaskList** out_list) {
  if (out_list == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  *out_list = NULL;
  MucTaskList* list = (MucTaskList*)calloc(1, sizeof(MucTaskList));
  if (list == NULL) return MUC_TASK_ERR_OUT_OF_MEMORY;
  *out_list = list;
  return MUC_TASK_OK;
}

MucTaskStatus muc_task_list_spawn(MucTaskList* list, MucTaskEntry entry, void* argument,
                                  void (*release)(void*), size_t stack_bytes) {
  if (list == NULL || entry == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (list->count == list->capacity) {
    const size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
    MucTask** grown = (MucTask**)realloc(list->tasks, next * sizeof(MucTask*));
    if (grown == NULL) return MUC_TASK_ERR_OUT_OF_MEMORY;
    list->tasks = grown;
    list->capacity = next;
  }
  MucTask* task = NULL;
  const MucTaskStatus status =
      spawn_task(entry, argument, release, stack_bytes, &task);
  if (status != MUC_TASK_OK) return status;
  list->tasks[list->count++] = task;
  return MUC_TASK_OK;
}

MucTaskStatus muc_task_list_join(MucTaskList* list, MucTaskException* out_exception) {
  if (list == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (out_exception != NULL) {
    out_exception->type_descriptor = NULL;
    out_exception->payload = NULL;
    out_exception->drop = NULL;
  }
  MucTaskStatus result = MUC_TASK_OK;
  for (size_t i = 0; i < list->count; ++i) {
    if (result != MUC_TASK_OK) {
      (void)muc_task_join(list->tasks[i], NULL);
      continue;
    }
    MucTaskException exception = {NULL, NULL, NULL};
    const MucTaskStatus status =
        muc_task_join(list->tasks[i], out_exception != NULL ? &exception : NULL);
    if (status != MUC_TASK_OK) {
      result = status;
      continue;
    }
    if (exception.type_descriptor == NULL) continue;
    if (out_exception != NULL && out_exception->type_descriptor == NULL) {
      *out_exception = exception;
    } else {
      // The join result carries only the first boundary exception; release the rest.
      release_exception_record(exception.payload, exception.drop);
    }
  }
  free(list->tasks);
  free(list);
  return result;
}

MucTaskStatus muc_task_list_join_all(MucTaskList* list, MucTaskException** out_records,
                                     size_t* out_count) {
  if (list == NULL || out_records == NULL || out_count == NULL) {
    return MUC_TASK_ERR_INVALID_ARGUMENT;
  }
  *out_records = NULL;
  *out_count = 0;
  MucTaskException* records = NULL;
  if (list->count > 0) {
    records = (MucTaskException*)calloc(list->count, sizeof(MucTaskException));
    if (records == NULL) {
      for (size_t i = 0; i < list->count; ++i) {
        MucTaskException discarded = {NULL, NULL, NULL};
        (void)muc_task_join(list->tasks[i], &discarded);
        release_exception_record(discarded.payload, discarded.drop);
      }
      free(list->tasks);
      free(list);
      return MUC_TASK_ERR_OUT_OF_MEMORY;
    }
  }
  size_t count = 0;
  MucTaskStatus result = MUC_TASK_OK;
  for (size_t i = 0; i < list->count; ++i) {
    MucTaskException exception = {NULL, NULL, NULL};
    const MucTaskStatus status = muc_task_join(list->tasks[i], &exception);
    if (status != MUC_TASK_OK) {
      release_exception_record(exception.payload, exception.drop);
      if (result == MUC_TASK_OK) result = status;
      continue;
    }
    if (exception.type_descriptor != NULL) {
      records[count++] = exception;
    }
  }
  free(list->tasks);
  free(list);
  if (result != MUC_TASK_OK) {
    for (size_t i = 0; i < count; ++i) {
      release_exception_record(records[i].payload, records[i].drop);
    }
    free(records);
    records = NULL;
    count = 0;
  } else if (count == 0) {
    free(records);
    records = NULL;
  }
  *out_records = records;
  *out_count = count;
  return result;
}

void muc_task_exceptions_free(MucTaskException* records) { free(records); }

static MucTaskStatus run_main_until_done(MucTask* target) {
  MucCarrier* carrier = &g_runtime.carriers[0];
  tls_carrier = carrier;
  mutex_lock(&g_runtime.lock);
  while (!task_finished_locked(target)) {
    MucTask* next = carrier_take_task_locked(carrier);
    if (next == NULL) {
      if (ready_task_count_locked() == 0 && g_runtime.running_tasks == 0) {
        mutex_unlock(&g_runtime.lock);
        return MUC_TASK_ERR_DEADLOCK;
      }
      // Fallback wait: timed poll on carrier 0's scheduler condition variable.
      cond_wait_until(&carrier->cond, &g_runtime.lock, monotonic_now_ns() + 1000000ull);
      continue;
    }
    tls_current = next;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&carrier->root_context, &next->context);
    tls_current = NULL;
    MucTask* detached_done = after_task_switch(next);
    if (detached_done != NULL) dispose_detached_task(detached_done);
    mutex_lock(&g_runtime.lock);
  }
  mutex_unlock(&g_runtime.lock);
  return MUC_TASK_OK;
}

static void block_current_locked(MucTask* self, MucTask** waiters);

MucTaskStatus muc_task_join(MucTask* task, MucTaskException* out_exception) {
  if (!g_runtime.initialized) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (task == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (task == current_task_tls()) return MUC_TASK_ERR_BUSY;
  check_no_yield_locked();
  if (out_exception != NULL) {
    out_exception->type_descriptor = NULL;
    out_exception->payload = NULL;
    out_exception->drop = NULL;
  }
  void* discarded_payload = NULL;
  void (*discarded_drop)(void*) = NULL;

  bool lock_held = false;
  if (tls_current == NULL) {
    if (!is_main_thread_tls()) return MUC_TASK_ERR_INVALID_ARGUMENT;
    const MucTaskStatus status = run_main_until_done(task);
    if (status != MUC_TASK_OK) return status;
  } else if (current_carrier_tls() == NULL) {
    // Thread root task (`std.thread`): it has no carrier context to switch back to, so it
    // blocks the OS thread on its stack condvar while registered on the target's waiters.
    MucTask* self = current_task_tls();
    mutex_lock(&g_runtime.lock);
    while (!task_finished_locked(task)) {
      block_current_locked(self, &task->waiters);
    }
    lock_held = true;
  } else {
    MucTask* self = current_task_tls();
    mutex_lock(&g_runtime.lock);
    while (!task_finished_locked(task)) {
      self->state = MUC_TASK_BLOCKED;
      self->wait_next = task->waiters;
      task->waiters = self;
      mutex_unlock(&g_runtime.lock);
      muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
      mutex_lock(&g_runtime.lock);
      self = current_task_tls();
      if (self == NULL) {
        mutex_unlock(&g_runtime.lock);
        return MUC_TASK_ERR_DEADLOCK;
      }
    }
    lock_held = true;
  }

  if (!lock_held) mutex_lock(&g_runtime.lock);
  if (task->exception_present) {
    if (out_exception != NULL) {
      out_exception->type_descriptor = task->exception_type;
      out_exception->payload = task->exception_payload;
      out_exception->drop = task->exception_drop;
    } else {
      discarded_payload = task->exception_payload;
      discarded_drop = task->exception_drop;
    }
    task->exception_present = 0;
    task->exception_type = NULL;
    task->exception_payload = NULL;
    task->exception_drop = NULL;
  }
  if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
  live_task_unlink_locked(task);
  mutex_unlock(&g_runtime.lock);
  // Release a discarded boundary exception outside the scheduler lock: the dynamic
  // drop hook may call into Mulan code.
  if (discarded_payload != NULL || discarded_drop != NULL) {
    release_exception_record(discarded_payload, discarded_drop);
  }
  stack_free(&task->stack);
  free(task);
  return MUC_TASK_OK;
}

void muc_task_yield(void) {
  if (!g_runtime.initialized) return;
  check_no_yield_locked();
  MucTask* current = current_task_tls();
  if (current != NULL) {
    if (current_carrier_tls() == NULL) return;  // thread root task: no carrier to yield
    mutex_lock(&g_runtime.lock);
    current->state = MUC_TASK_READY;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&current->context, &current_carrier_tls()->root_context);
    return;
  }
  if (!is_main_thread_tls()) return;
  MucCarrier* carrier = &g_runtime.carriers[0];
  tls_carrier = carrier;
  mutex_lock(&g_runtime.lock);
  MucTask* next = carrier_take_task_locked(carrier);
  if (next == NULL) {
    mutex_unlock(&g_runtime.lock);
    return;
  }
  tls_current = next;
  mutex_unlock(&g_runtime.lock);
  muc_ctx_switch(&carrier->root_context, &next->context);
  tls_current = NULL;
  MucTask* detached_done = after_task_switch(next);
  if (detached_done != NULL) dispose_detached_task(detached_done);
}

MucTask* muc_task_current(void) { return current_task_tls(); }

uint64_t muc_task_current_id(void) {
  if (current_task_tls() != NULL) return current_task_tls()->id;
  if (is_main_thread_tls() && g_runtime.initialized) return g_runtime.root_task_id;
  return 0;
}

uint64_t muc_task_current_carrier_id(void) {
  return current_carrier_tls() != NULL ? (uint64_t)current_carrier_tls()->index + 1u : 0u;
}

void muc_task_set_exception_drop(const void* type_descriptor, void* payload,
                                 void (*drop)(void*)) {
  if (!g_runtime.initialized || tls_current == NULL) {
    runtime_abort("boundary exception captured outside a task");
  }
  mutex_lock(&g_runtime.lock);
  MucTask* task = current_task_tls();
  if (task->exception_present) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("task boundary captured more than one exception");
  }
  task->exception_present = 1;
  task->exception_type = type_descriptor;
  task->exception_payload = payload;
  task->exception_drop = drop;
  mutex_unlock(&g_runtime.lock);
}

void muc_task_set_exception(const void* type_descriptor, void* payload) {
  muc_task_set_exception_drop(type_descriptor, payload, NULL);
}

void muc_rt_exception_release(void* payload, void* drop) {
  if (payload == NULL || drop == NULL) return;
  // The ABI transfers the drop hook as an opaque pointer; copy it into a function pointer
  // instead of casting an object pointer (ISO C forbids the direct conversion).
  void (*release)(void*) = NULL;
  memcpy(&release, &drop, sizeof(release));
  release(payload);
}

int muc_task_current_stack_bounds(void** out_low, void** out_high) {
  if (!g_runtime.initialized || tls_current == NULL) {
    if (out_low != NULL) *out_low = NULL;
    if (out_high != NULL) *out_high = NULL;
    return 0;
  }
  MucTask* current = current_task_tls();
  void* low = current->stack.stack_low;
#if defined(_WIN32)
  if (current == &g_runtime.root_task || current->thread_root) {
    // Root OS stacks grow on demand: TEB StackLimit is the live committed lower bound,
    // whereas the value captured at runtime init becomes stale after stack growth.
    __asm__ volatile("movq %%gs:0x10, %0" : "=r"(low));
  }
#endif
  if (out_low != NULL) *out_low = low;
  if (out_high != NULL) *out_high = current->stack.stack_high;
  return 1;
}

static uintptr_t current_stack_pointer_estimate(void) {
  volatile char marker = 0;
  return (uintptr_t)&marker;
}

size_t muc_task_current_stack_remaining(void) {
  if (!g_runtime.initialized || tls_current == NULL) return 0;
  const uintptr_t sp = current_stack_pointer_estimate();
  MucTask* current = current_task_tls();
  uintptr_t limit = (uintptr_t)current->stack.stack_low;
#if defined(_WIN32)
  if (current == &g_runtime.root_task || current->thread_root) {
    void* live_limit = NULL;
    __asm__ volatile("movq %%gs:0x10, %0" : "=r"(live_limit));
    limit = (uintptr_t)live_limit;
  }
#endif
  return sp > limit ? (size_t)(sp - limit) : 0;
}

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
// Windows x64: walk the saved context with the system unwinder (RtlVirtualUnwind) using
// the PE unwind info. Frame-pointer chains are not available here: GCC on MinGW keeps RBP
// as an SEH frame base (rbp = rsp + constant) instead of a classic [rbp]=prev/[rbp+8]=ret
// chain.
static size_t suspended_task_backtrace_windows(const MucTask* task, uintptr_t* frames,
                                               size_t max_frames) {
  const uintptr_t base = (uintptr_t)task->context.sp;
  if (base == 0) return 0;
  const uintptr_t low = (uintptr_t)task->stack.stack_low;
  const uintptr_t high = (uintptr_t)task->stack.stack_high;
  CONTEXT context;
  memset(&context, 0, sizeof(context));
  context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_FLOATING_POINT;
  // Saved frame (muc_context_x86_64.S, _WIN32): xmm6-xmm15 at sp+0..159, r15..rbp at
  // sp+176..232, return address at sp+240.
  context.Rip = *(DWORD64*)(base + 240);
  context.Rsp = (DWORD64)(base + 248);
  context.Rbp = *(DWORD64*)(base + 232);
  context.Rbx = *(DWORD64*)(base + 224);
  context.Rdi = *(DWORD64*)(base + 216);
  context.Rsi = *(DWORD64*)(base + 208);
  context.R12 = *(DWORD64*)(base + 200);
  context.R13 = *(DWORD64*)(base + 192);
  context.R14 = *(DWORD64*)(base + 184);
  context.R15 = *(DWORD64*)(base + 176);
  memcpy(&context.Xmm6, (const void*)base, sizeof(M128A) * 10u);
  context.MxCsr = *(const DWORD*)(base + 160);

  size_t count = 0;
  while (count < max_frames && context.Rip != 0) {
    frames[count++] = (uintptr_t)context.Rip;
    DWORD64 image_base = 0;
    PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image_base, NULL);
    if (function == NULL) {
      // Leaf function: the return address is at the top of the stack.
      if (context.Rsp < low || high < 8 || context.Rsp > high - 8) break;
      const DWORD64 next = *(const DWORD64*)context.Rsp;
      context.Rsp += 8;
      context.Rip = next;
      continue;
    }
    PVOID handler_data = NULL;
    DWORD64 establisher_frame = 0;
    KNONVOLATILE_CONTEXT_POINTERS nonvolatile;
    memset(&nonvolatile, 0, sizeof(nonvolatile));
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, context.Rip, function, &context,
                     &handler_data, &establisher_frame, &nonvolatile);
    if (context.Rsp < low || context.Rsp > high) break;
  }
  return count;
}
#else
// System V x86_64 and aarch64 (Linux): walk the frame-pointer chain from the saved switch
// frame (runtime compiled with -fno-omit-frame-pointer, generated code frame-pointer=all).
// Returns (pc, fp) reconstructed from muc_ctx_switch's saved frame.
static int suspended_frame_start(const MucTask* task, uintptr_t* out_pc, uintptr_t* out_fp) {
  const uintptr_t sp = (uintptr_t)task->context.sp;
  if (sp == 0) return 0;
#if defined(__x86_64__)
  // x86_64 System V switch: pushes rbp,rbx,r12-r15 (48 bytes), then sub rsp,16.
  // The return address is at sp+64 and the saved rbp at sp+56.
  *out_pc = *(const uintptr_t*)(sp + 64);
  *out_fp = *(const uintptr_t*)(sp + 56);
#elif defined(__aarch64__)
  // aarch64 switch: 176-byte frame holding x19-x30, d8-d15, fpcr/fpsr; saved x29 at
  // sp+80 and the return address (x30) at sp+88.
  *out_pc = *(const uintptr_t*)(sp + 88);
  *out_fp = *(const uintptr_t*)(sp + 80);
#else
  return 0;
#endif
  return *out_pc != 0;
}

static size_t suspended_task_backtrace_frame_pointers(const MucTask* task,
                                                      uintptr_t* frames,
                                                      size_t max_frames) {
  uintptr_t pc = 0;
  uintptr_t fp = 0;
  if (!suspended_frame_start(task, &pc, &fp)) return 0;
  const uintptr_t low = (uintptr_t)task->stack.stack_low;
  const uintptr_t high = (uintptr_t)task->stack.stack_high;
  size_t count = 0;
  while (count < max_frames) {
    frames[count++] = pc;
    if (fp == 0 || high < 2u * sizeof(uintptr_t)) break;
    // Frame pointers live in the task's own stack and must ascend as the chain unwinds.
    if (fp < low || fp > high - 2u * sizeof(uintptr_t)) break;
    if ((fp & (sizeof(uintptr_t) - 1u)) != 0) break;
    const uintptr_t next_pc = *(const uintptr_t*)(fp + sizeof(uintptr_t));
    const uintptr_t next_fp = *(const uintptr_t*)(fp);
    if (next_pc == 0) break;
    if (next_fp != 0 && next_fp <= fp) break;
    pc = next_pc;
    fp = next_fp;
  }
  return count;
}
#endif

size_t muc_task_suspended_backtrace(const MucTask* task, uintptr_t* frames,
                                    size_t max_frames) {
  if (task == NULL || frames == NULL || max_frames == 0) return 0;
  if (!g_runtime.initialized) return 0;
  if (task->state != MUC_TASK_BLOCKED) return 0;
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
  return suspended_task_backtrace_windows(task, frames, max_frames);
#else
  return suspended_task_backtrace_frame_pointers(task, frames, max_frames);
#endif
}

// Function-entry safepoint (called by generated code at every function entry and by the
// loop-backedge slow path): validates/grows the current task's stack, then performs the
// cooperative preemption poll. Preemption is a safepoint poll, not a signal: a task is
// asked to yield when its time slice (g_runtime.preempt_quantum_ns) is exhausted and it
// holds no lock section (lock_depth == 0).
// ---- cooperative preemption poll ----
static void preemption_poll(MucTask* current) {
  if (g_runtime.preempt_quantum_ns == 0) return;
  if (current->lock_depth > 0) return;  // preemption-disabled (lock{} / SpinLock)
  MucCarrier* carrier = current_carrier_tls();
  if (carrier == NULL) return;  // thread-root task or unattached OS thread
  if (current->slice_start_ns == 0) {
    current->slice_start_ns = monotonic_now_ns();
    current->poll_ticks = 0;
    return;
  }
  current->poll_ticks += 1u;
  if ((current->poll_ticks & 15u) != 0u) return;  // sample the clock every 16 safepoints
  const uint64_t now = monotonic_now_ns();
  if (now - current->slice_start_ns < g_runtime.preempt_quantum_ns) return;
  current->slice_start_ns = 0;
  current->poll_ticks = 0;
  mutex_lock(&g_runtime.lock);
  current->state = MUC_TASK_READY;
  mutex_unlock(&g_runtime.lock);
  // Returns to the carrier scheduler loop, which enqueues this task at the tail.
  muc_ctx_switch(&current->context, &carrier->root_context);
}

int muc_task_stack_check(void) {
  if (!g_runtime.initialized) return 0;
  MucTask* current = current_task_tls();
  if (current == NULL) return 0;
#if defined(_WIN32)
  // Root OS stacks grow on demand; their TEB limit cached at initialization is not a
  // fixed lower bound. Guard-page/STACK_OVERFLOW faults cover those roots instead.
  const int os_stack_root = (current == &g_runtime.root_task || current->thread_root) ? 1 : 0;
#else
  const int os_stack_root = 0;
#endif
  int overflow = 0;
  if (!os_stack_root) {
    const uintptr_t sp = current_stack_pointer_estimate();
    const uintptr_t limit = (uintptr_t)current->stack.stack_low;
    uintptr_t commit_low = (uintptr_t)current->stack.commit_low;
    if (commit_low == 0) commit_low = limit;  // OS-provided stacks commit eagerly
    const size_t margin = stack_check_margin(&current->stack);
    // Demand-commit: grow the committed range downward while the SP approaches it.
    while (sp < commit_low + margin && commit_low > limit) {
      const uintptr_t next = (commit_low - limit) > MUC_STACK_GROW_CHUNK_BYTES
                                 ? commit_low - MUC_STACK_GROW_CHUNK_BYTES
                                 : limit;
      if (!stack_commit_range((void*)next, commit_low - next)) break;
      current->stack.commit_low = (void*)next;
      commit_low = next;
    }
    // Exhausted: the generated code turns this into a catchable StackOverflowException.
    // The margin is the reserve for running the catch handler and frame cleanup; while
    // unwinding inside it the check must stay quiet, otherwise the destructor calls on
    // the way out raise a second overflow instead of letting the handler return.
    const uintptr_t threshold = commit_low + margin;
    if (current->stack_overflow_suppressed) {
      if (sp >= threshold) {
        current->stack_overflow_suppressed = 0;
      } else {
        const uintptr_t floor = limit + current->stack.page_size;
        if (sp < floor) overflow = 1;
      }
    } else if (sp < threshold) {
      current->stack_overflow_suppressed = 1;
      overflow = 1;
    }
  }
  if (overflow) return 1;
  preemption_poll(current);
  return 0;
}

void muc_task_preempt_poll(void) {
  if (!g_runtime.initialized) return;
  MucTask* current = current_task_tls();
  if (current == NULL) return;
  preemption_poll(current);
}

// Blocks the current task on `waiters`; caller holds g_runtime.lock and returns with it
// held. Fiber tasks park on their carrier; OS-thread root tasks cannot switch contexts and
// block the OS thread on a stack-local condition variable signaled by wake_task_locked.
static void block_current_locked(MucTask* self, MucTask** waiters) {
  if (self->thread_root) {
    MucCond cond;
    if (!cond_init(&cond)) runtime_abort("condition variable init failed");
    self->state = MUC_TASK_BLOCKED;
    self->wait_next = *waiters;
    *waiters = self;
    self->thread_wait_cond = &cond;
    while (self->state == MUC_TASK_BLOCKED) cond_wait(&cond, &g_runtime.lock);
    self->thread_wait_cond = NULL;
    cond_destroy(&cond);
    self->state = MUC_TASK_RUNNING;
    return;
  }
  self->state = MUC_TASK_BLOCKED;
  self->wait_next = *waiters;
  *waiters = self;
  mutex_unlock(&g_runtime.lock);
  muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
  mutex_lock(&g_runtime.lock);
}

static void park_current_locked(MucTask** waiters) {
  MucTask* self = current_task_tls();
  if (self == NULL || (tls_carrier == NULL && !self->thread_root)) {
    runtime_abort("blocking synchronization called outside a task");
  }
  block_current_locked(self, waiters);
}

static void wake_one_locked(MucTask** waiters) {
  MucTask* task = *waiters;
  if (task == NULL) return;
  *waiters = task->wait_next;
  task->wait_next = NULL;
  wake_task_locked(task);
}

void muc_task_mutex_init(MucTaskMutex* mutex) {
  if (mutex == NULL) return;
  memset(mutex, 0, sizeof(*mutex));
}

void muc_task_mutex_lock(MucTaskMutex* mutex) {
  if (mutex == NULL) runtime_abort("mutex lock on null mutex");
  mutex_lock(&g_runtime.lock);
  while (mutex->locked) park_current_locked(&mutex->waiters);
  mutex->locked = 1;
  mutex->owner = muc_task_current_id();
  mutex_unlock(&g_runtime.lock);
}

int muc_task_mutex_try_lock(MucTaskMutex* mutex) {
  if (mutex == NULL) return 0;
  mutex_lock(&g_runtime.lock);
  if (mutex->locked) {
    mutex_unlock(&g_runtime.lock);
    return 0;
  }
  mutex->locked = 1;
  mutex->owner = muc_task_current_id();
  mutex_unlock(&g_runtime.lock);
  return 1;
}

void muc_task_mutex_unlock(MucTaskMutex* mutex) {
  if (mutex == NULL) runtime_abort("mutex unlock on null mutex");
  mutex_lock(&g_runtime.lock);
  if (!mutex->locked || mutex->owner != muc_task_current_id()) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("mutex unlock by a non-owning task");
  }
  mutex->locked = 0;
  mutex->owner = 0;
  wake_one_locked(&mutex->waiters);
  mutex_unlock(&g_runtime.lock);
}

void muc_task_condvar_init(MucTaskCondvar* condvar) {
  if (condvar == NULL) return;
  memset(condvar, 0, sizeof(*condvar));
}

void muc_task_condvar_wait(MucTaskCondvar* condvar, MucTaskMutex* mutex) {
  if (condvar == NULL || mutex == NULL) runtime_abort("condvar wait on null object");
  mutex_lock(&g_runtime.lock);
  const uint64_t self_id = muc_task_current_id();
  if (!mutex->locked || mutex->owner != self_id) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("condvar wait without owning its mutex");
  }
  MucTask* self = current_task_tls();
  if (self == NULL || (tls_carrier == NULL && !self->thread_root)) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("condvar wait outside a task");
  }
  check_no_yield_locked();
  if (self->thread_root) {
    MucCond cond;
    if (!cond_init(&cond)) {
      mutex_unlock(&g_runtime.lock);
      runtime_abort("condition variable init failed");
    }
    mutex->locked = 0;
    mutex->owner = 0;
    wake_one_locked(&mutex->waiters);
    self->state = MUC_TASK_BLOCKED;
    self->wait_next = condvar->waiters;
    condvar->waiters = self;
    self->thread_wait_cond = &cond;
    while (self->state == MUC_TASK_BLOCKED) cond_wait(&cond, &g_runtime.lock);
    self->thread_wait_cond = NULL;
    cond_destroy(&cond);
    self->state = MUC_TASK_RUNNING;
  } else {
    mutex->locked = 0;
    mutex->owner = 0;
    wake_one_locked(&mutex->waiters);
    self->state = MUC_TASK_BLOCKED;
    self->wait_next = condvar->waiters;
    condvar->waiters = self;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
    mutex_lock(&g_runtime.lock);
  }
  while (mutex->locked) park_current_locked(&mutex->waiters);
  mutex->locked = 1;
  mutex->owner = muc_task_current_id();
  mutex_unlock(&g_runtime.lock);
}

void muc_task_condvar_signal(MucTaskCondvar* condvar) {
  if (condvar == NULL) return;
  mutex_lock(&g_runtime.lock);
  wake_one_locked(&condvar->waiters);
  mutex_unlock(&g_runtime.lock);
}

void muc_task_condvar_broadcast(MucTaskCondvar* condvar) {
  if (condvar == NULL) return;
  mutex_lock(&g_runtime.lock);
  wake_waiters_locked(&condvar->waiters);
  mutex_unlock(&g_runtime.lock);
}

void muc_task_semaphore_init(MucTaskSemaphore* semaphore, int64_t initial_count) {
  if (semaphore == NULL) return;
  if (initial_count < 0) runtime_abort("negative semaphore initial count");
  memset(semaphore, 0, sizeof(*semaphore));
  semaphore->count = initial_count;
}

void muc_task_semaphore_acquire(MucTaskSemaphore* semaphore) {
  if (semaphore == NULL) runtime_abort("semaphore acquire on null semaphore");
  mutex_lock(&g_runtime.lock);
  while (semaphore->count == 0) park_current_locked(&semaphore->waiters);
  --semaphore->count;
  mutex_unlock(&g_runtime.lock);
}

int muc_task_semaphore_try_acquire(MucTaskSemaphore* semaphore) {
  if (semaphore == NULL) return 0;
  mutex_lock(&g_runtime.lock);
  if (semaphore->count == 0) {
    mutex_unlock(&g_runtime.lock);
    return 0;
  }
  --semaphore->count;
  mutex_unlock(&g_runtime.lock);
  return 1;
}

void muc_task_semaphore_release(MucTaskSemaphore* semaphore) {
  if (semaphore == NULL) runtime_abort("semaphore release on null semaphore");
  mutex_lock(&g_runtime.lock);
  ++semaphore->count;
  wake_one_locked(&semaphore->waiters);
  mutex_unlock(&g_runtime.lock);
}

void muc_task_barrier_init(MucTaskBarrier* barrier, size_t parties) {
  if (barrier == NULL) return;
  if (parties == 0) runtime_abort("barrier requires at least one party");
  memset(barrier, 0, sizeof(*barrier));
  barrier->parties = parties;
}

void muc_task_barrier_wait(MucTaskBarrier* barrier) {
  if (barrier == NULL) runtime_abort("barrier wait on null barrier");
  mutex_lock(&g_runtime.lock);
  const uint64_t generation = barrier->generation;
  ++barrier->arrived;
  if (barrier->arrived == barrier->parties) {
    barrier->arrived = 0;
    ++barrier->generation;
    wake_waiters_locked(&barrier->waiters);
  } else {
    while (barrier->generation == generation) {
      park_current_locked(&barrier->waiters);
    }
  }
  mutex_unlock(&g_runtime.lock);
}

void muc_task_once_init(MucTaskOnce* once) {
  if (once == NULL) return;
  memset(once, 0, sizeof(*once));
}

void muc_task_once_call(MucTaskOnce* once, void (*function)(void*), void* argument) {
  if (once == NULL || function == NULL) runtime_abort("once call on null object");
  mutex_lock(&g_runtime.lock);
  while (once->state == 1) park_current_locked(&once->waiters);
  if (once->state == 2) {
    mutex_unlock(&g_runtime.lock);
    return;
  }
  once->state = 1;
  mutex_unlock(&g_runtime.lock);
  function(argument);
  mutex_lock(&g_runtime.lock);
  once->state = 2;
  wake_waiters_locked(&once->waiters);
  mutex_unlock(&g_runtime.lock);
}

void muc_task_rwlock_init(MucTaskRwLock* lock) {
  if (lock == NULL) return;
  memset(lock, 0, sizeof(*lock));
}

void muc_task_rwlock_read_lock(MucTaskRwLock* lock) {
  if (lock == NULL) runtime_abort("rwlock read lock on null lock");
  mutex_lock(&g_runtime.lock);
  while (lock->writer_active || lock->writers_waiting > 0) {
    park_current_locked(&lock->waiters);
  }
  ++lock->readers;
  mutex_unlock(&g_runtime.lock);
}

int muc_task_rwlock_try_read_lock(MucTaskRwLock* lock) {
  if (lock == NULL) return 0;
  mutex_lock(&g_runtime.lock);
  if (lock->writer_active || lock->writers_waiting > 0) {
    mutex_unlock(&g_runtime.lock);
    return 0;
  }
  ++lock->readers;
  mutex_unlock(&g_runtime.lock);
  return 1;
}

void muc_task_rwlock_read_unlock(MucTaskRwLock* lock) {
  if (lock == NULL) runtime_abort("rwlock read unlock on null lock");
  mutex_lock(&g_runtime.lock);
  if (lock->readers == 0) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("rwlock read unlock without a reader");
  }
  --lock->readers;
  if (lock->readers == 0) {
    wake_waiters_locked(&lock->waiters);
  }
  mutex_unlock(&g_runtime.lock);
}

void muc_task_rwlock_write_lock(MucTaskRwLock* lock) {
  if (lock == NULL) runtime_abort("rwlock write lock on null lock");
  mutex_lock(&g_runtime.lock);
  ++lock->writers_waiting;
  while (lock->writer_active || lock->readers != 0) {
    park_current_locked(&lock->waiters);
  }
  --lock->writers_waiting;
  lock->writer_active = 1;
  lock->writer = muc_task_current_id();
  mutex_unlock(&g_runtime.lock);
}

int muc_task_rwlock_try_write_lock(MucTaskRwLock* lock) {
  if (lock == NULL) return 0;
  mutex_lock(&g_runtime.lock);
  if (lock->writer_active || lock->readers != 0) {
    mutex_unlock(&g_runtime.lock);
    return 0;
  }
  lock->writer_active = 1;
  lock->writer = muc_task_current_id();
  mutex_unlock(&g_runtime.lock);
  return 1;
}

void muc_task_rwlock_write_unlock(MucTaskRwLock* lock) {
  if (lock == NULL) runtime_abort("rwlock write unlock on null lock");
  mutex_lock(&g_runtime.lock);
  if (!lock->writer_active || lock->writer != muc_task_current_id()) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("rwlock write unlock by a non-owning task");
  }
  lock->writer_active = 0;
  lock->writer = 0;
  wake_waiters_locked(&lock->waiters);
  mutex_unlock(&g_runtime.lock);
}

// Shared wait core for wait32/wait_many. Validates arguments, re-checks the words under
// the runtime lock, registers stack-local links and an optional deadline timer, then
// parks (carrier task) or blocks on a per-waiter condition variable (OS thread).
static MucWaitStatus wait_words(const MucWaitWord* words, size_t count, int64_t timeout_ns,
                                const uint32_t* cancel_word, size_t* out_index) {
  if (out_index != NULL) *out_index = 0;
  if (words == NULL || count == 0) return MUC_WAIT_INVALID;
  for (size_t i = 0; i < count; ++i) {
    if (words[i].address == NULL || (((uintptr_t)words[i].address) & 3u) != 0) {
      return MUC_WAIT_INVALID;
    }
  }
  const int has_cancel = cancel_word != NULL ? 1 : 0;
  if (has_cancel) {
    if ((((uintptr_t)cancel_word) & 3u) != 0) return MUC_WAIT_INVALID;
    if (__atomic_load_n(cancel_word, __ATOMIC_ACQUIRE) != 0u) return MUC_WAIT_CANCELED;
  }
  for (size_t i = 0; i < count; ++i) {
    if (__atomic_load_n((const uint32_t*)words[i].address, __ATOMIC_ACQUIRE) !=
        words[i].expected) {
      if (out_index != NULL) *out_index = i;
      return MUC_WAIT_OK;
    }
  }
  if (timeout_ns == 0) return MUC_WAIT_TIMEOUT;
  check_no_yield_locked();
  if (!g_runtime.initialized) {
    // A lock/condvar outside any task triggers the same lazy initialization a first
    // spawn would; std.sync programs without tasks still get a usable wait table.
    if (muc_task_runtime_init() != MUC_TASK_OK) return MUC_WAIT_INVALID;
  }

  MucTask* self = current_task_tls();
  const int carrier_task = self != NULL && tls_carrier != NULL;
  if (carrier_task && __atomic_load_n(&self->cancel_flag, __ATOMIC_ACQUIRE) != 0u) {
    return MUC_WAIT_CANCELED;
  }
  // A carrier task also registers a link on its own cancel flag: muc_task_cancel bumps
  // the flag and wakes wait32/wait_many waiters with MUC_WAIT_CANCELED.
  const int has_task_cancel = carrier_task ? 1 : 0;
  const size_t link_count = count + (has_cancel ? 1u : 0u) + (has_task_cancel ? 1u : 0u);
  MucWaitLink links[link_count];  // stack-local registrations; wake unlinks before return
  MucWaitNode node;
  memset(&node, 0, sizeof(node));
  node.task = NULL;
  node.links = links;
  node.link_count = link_count;
  const size_t cancel_slot = count;
  for (size_t i = 0; i < link_count; ++i) {
    memset(&links[i], 0, sizeof(links[i]));
    links[i].owner = &node;
    links[i].index = i;
    if (i < count) {
      links[i].address = words[i].address;
    } else if (has_cancel && i == cancel_slot) {
      links[i].address = (void*)(uintptr_t)cancel_word;
      links[i].cancel_link = 1;
    } else {
      links[i].address = (void*)&self->cancel_flag;
      links[i].cancel_link = 1;
    }
  }
  if (carrier_task) node.task = self;
  const uint64_t deadline_ns =
      timeout_ns > 0 ? monotonic_now_ns() + (uint64_t)timeout_ns : 0;

  // Registration and the park transition happen under the full nested lock chain
  // (wait_lock -> timer_lock -> scheduler lock) so a concurrent wake cannot slip in
  // between the re-check, the link registration and setting the task BLOCKED.
  mutex_lock(&g_runtime.wait_lock);
  mutex_lock(&g_runtime.timer_lock);
  if (carrier_task) mutex_lock(&g_runtime.lock);
  // Re-check under the locks so a concurrent wake cannot slip in before registration.
  if (has_cancel && __atomic_load_n(cancel_word, __ATOMIC_ACQUIRE) != 0u) {
    if (carrier_task) mutex_unlock(&g_runtime.lock);
    mutex_unlock(&g_runtime.timer_lock);
    mutex_unlock(&g_runtime.wait_lock);
    return MUC_WAIT_CANCELED;
  }
  if (carrier_task && __atomic_load_n(&self->cancel_flag, __ATOMIC_ACQUIRE) != 0u) {
    mutex_unlock(&g_runtime.lock);
    mutex_unlock(&g_runtime.timer_lock);
    mutex_unlock(&g_runtime.wait_lock);
    return MUC_WAIT_CANCELED;
  }
  for (size_t i = 0; i < count; ++i) {
    if (__atomic_load_n((const uint32_t*)words[i].address, __ATOMIC_ACQUIRE) !=
        words[i].expected) {
      if (carrier_task) mutex_unlock(&g_runtime.lock);
      mutex_unlock(&g_runtime.timer_lock);
      mutex_unlock(&g_runtime.wait_lock);
      if (out_index != NULL) *out_index = i;
      return MUC_WAIT_OK;
    }
  }
  for (size_t i = 0; i < link_count; ++i) {
    wait_bucket_append_locked(wait_bucket_index(links[i].address), &links[i]);
  }
  if (carrier_task) {
    if (deadline_ns != 0) {
      node.timer.deadline_ns = deadline_ns;
      node.timer.owner = &node;
      timer_insert_locked(&node.timer);
    }
    check_no_yield_locked();
    self->state = MUC_TASK_BLOCKED;
    mutex_unlock(&g_runtime.lock);
    mutex_unlock(&g_runtime.timer_lock);
    mutex_unlock(&g_runtime.wait_lock);
    muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
    mutex_lock(&g_runtime.wait_lock);
    // Wake/timer expiry normally unlinked everything already; clean up defensively.
    wait_node_unlink_links_locked(&node);
    if (node.timer.armed) {
      mutex_lock(&g_runtime.timer_lock);
      timer_remove_locked(&node.timer);
      mutex_unlock(&g_runtime.timer_lock);
    }
    const int status = node.status;
    const size_t index = node.woken_index;
    mutex_unlock(&g_runtime.wait_lock);
    if (status == MUC_WAIT_OK && out_index != NULL) *out_index = index;
    return (MucWaitStatus)status;
  }
  // Plain OS thread (or a thread-root task / main thread before it becomes a root task):
  // no timer is armed for these waiters (the deadline bounds the futex wait directly).
  mutex_unlock(&g_runtime.timer_lock);
  while (!node.woken) {
    const uint32_t snapshot = __atomic_load_n(&node.futex_word, __ATOMIC_ACQUIRE);
    mutex_unlock(&g_runtime.wait_lock);
    wait_word_block(&node.futex_word, snapshot, deadline_ns);
    mutex_lock(&g_runtime.wait_lock);
    if (!node.woken && deadline_ns != 0 && monotonic_now_ns() >= deadline_ns) {
      node.woken = 1;
      node.status = MUC_WAIT_TIMEOUT;
      node.woken_index = 0;
      wait_node_unlink_links_locked(&node);
    }
  }
  const int status = node.status;
  const size_t index = node.woken_index;
  mutex_unlock(&g_runtime.wait_lock);
  if (status == MUC_WAIT_OK && out_index != NULL) *out_index = index;
  return (MucWaitStatus)status;
}

MucWaitStatus muc_rt_wait32(void* address, uint32_t expected, int64_t timeout_ns) {
  MucWaitWord word;
  word.address = address;
  word.expected = expected;
  return wait_words(&word, 1, timeout_ns, NULL, NULL);
}

MucWaitStatus muc_rt_wait_many(const MucWaitWord* words, size_t count, int64_t timeout_ns,
                               const uint32_t* cancel_word, size_t* out_index) {
  return wait_words(words, count, timeout_ns, cancel_word, out_index);
}

static void wake32_locked(void* address, int32_t count) {
  const unsigned bucket = wait_bucket_index(address);
  int32_t woken = 0;
  for (;;) {
    int woke_one = 0;
    for (MucWaitLink* link = g_runtime.wait_buckets[bucket]; link != NULL;
         link = link->next) {
      if (link->address != address) continue;
      if (count > 0 && woken >= count) break;
      MucWaitNode* node = link->owner;
      if (link->cancel_link &&
          __atomic_load_n((const uint32_t*)link->address, __ATOMIC_ACQUIRE) == 0u) {
        continue;
      }
      if (node->woken) continue;
      ++woken;
      wait_node_complete_locked(node,
                                link->cancel_link ? MUC_WAIT_CANCELED : MUC_WAIT_OK,
                                link->index);
      woke_one = 1;
      break;  // the bucket list changed: restart the scan from the head
    }
    if (!woke_one) break;
    if (count > 0 && woken >= count) break;
  }
}

void muc_rt_wake32(void* address, int32_t count) {
  if (address == NULL || (((uintptr_t)address) & 3u) != 0 || count == 0) return;
  if (!g_runtime.initialized) return;
  mutex_lock(&g_runtime.wait_lock);
  wake32_locked(address, count);
  mutex_unlock(&g_runtime.wait_lock);
}

void muc_task_cancel(MucTask* task) {
  if (task == NULL || !g_runtime.initialized) return;
  __atomic_store_n(&task->cancel_flag, 1u, __ATOMIC_RELEASE);
  muc_rt_wake32(&task->cancel_flag, -1);
}

const uint32_t* muc_task_finish_word(MucTask* task) {
  if (task == NULL) return NULL;
  return &task->finish_word;
}

int muc_task_is_finished(MucTask* task) {
  if (task == NULL || !g_runtime.initialized) return 0;
  mutex_lock(&g_runtime.lock);
  const int finished = task_finished_locked(task);
  mutex_unlock(&g_runtime.lock);
  return finished;
}

void muc_task_detach(MucTask* task) {
  if (task == NULL || !g_runtime.initialized) return;
  int dispose_now = 0;
  mutex_lock(&g_runtime.lock);
  if (!task->detached) {
    task->detached = 1;
    if (task_finished_locked(task)) {
      if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
      live_task_unlink_locked(task);
      dispose_now = 1;
    }
  }
  mutex_unlock(&g_runtime.lock);
  if (dispose_now) dispose_detached_task(task);
}

void muc_task_sleep_ns(int64_t nanoseconds) {
  if (nanoseconds <= 0) return;
  MucTask* self = current_task_tls();
  if (self == NULL || tls_carrier == NULL) {
    // std.thread root tasks and plain OS threads: OS sleep.
    os_sleep_ns((uint64_t)nanoseconds);
    return;
  }
  MucTimer timer;
  memset(&timer, 0, sizeof(timer));
  timer.deadline_ns = monotonic_now_ns() + (uint64_t)nanoseconds;
  timer.sleep_task = self;
  mutex_lock(&g_runtime.timer_lock);
  check_no_yield_locked();
  timer_insert_locked(&timer);
  mutex_lock(&g_runtime.lock);
  self->state = MUC_TASK_BLOCKED;
  mutex_unlock(&g_runtime.lock);
  mutex_unlock(&g_runtime.timer_lock);
  muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
  mutex_lock(&g_runtime.timer_lock);
  if (timer.armed) timer_remove_locked(&timer);
  mutex_unlock(&g_runtime.timer_lock);
}
