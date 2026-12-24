// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

// owns:      task runtime Phase 1: M:N cooperative carriers, stacks, trampoline
// not:       platform context switch assembly (muc_context_x86_64.S)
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
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

#define MUC_TASK_CPUS_MAX 256u
#define MUC_TASK_STACK_GUARD_PAGES 1u
#define MUC_TASK_STACK_CHECK_MARGIN_BYTES 4096u
// Dispatcher stack for carrier 0: the main thread's own stack executes the root task,
// so the carrier-0 scheduler loop needs a separate stack to switch onto.
#define MUC_TASK_DISPATCH_STACK_BYTES (64u * 1024u)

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
  size_t usable_bytes;
  size_t page_size;
} MucStack;

typedef enum MucTaskState {
  MUC_TASK_READY = 0,
  MUC_TASK_RUNNING,
  MUC_TASK_BLOCKED,
  MUC_TASK_DONE,
} MucTaskState;

typedef struct MucCarrier MucCarrier;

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
  MucTask* waiters;    // tasks blocked in join on this task
  int exception_present;
  const void* exception_type;
  void* exception_payload;
  int lock_depth;
  void* local;
};

typedef struct MucTaskQueue {
  MucTask* head;
  MucTask* tail;
  size_t count;
} MucTaskQueue;

#if defined(_WIN32)
typedef CRITICAL_SECTION MucMutex;
typedef CONDITION_VARIABLE MucCond;
typedef HANDLE MucThread;
#else
typedef pthread_mutex_t MucMutex;
typedef pthread_cond_t MucCond;
typedef pthread_t MucThread;
#endif

struct MucCarrier {
  size_t index;
  MucContext root_context;
  MucTaskQueue queue;
  int sleeping;
  int thread_started;
  MucThread thread;
};

typedef struct MucRuntime {
  int initialized;
  int shutting_down;
  MucMutex lock;
  MucCond work_cond;
  MucCarrier* carriers;
  size_t carrier_count;
  MucTaskQueue global_queue;
  uint64_t next_task_id;
  uint64_t root_task_id;
  size_t default_stack_bytes;
  size_t live_tasks;
  size_t running_tasks;
  int root_lock_depth;
  void* root_local;
  // Main thread root task (id 1): runs on the main OS stack, pinned to carrier 0.
  MucTask root_task;
  MucStack root_dispatch_stack;
} MucRuntime;

static MucRuntime g_runtime;

// Address-keyed wait table for `muc_rt_wait32`/`muc_rt_wake32`. Buckets are protected
// by g_runtime.lock. Wait nodes live on the waiting task's fiber stack (stable across
// suspension) or on the waiting OS thread's stack; wake unlinks them before returning.
#define MUC_WAIT_BUCKETS 64u
typedef struct MucWaitNode {
  struct MucWaitNode* next;
  MucTask* task;  // non-NULL for a fiber task waiter, NULL for an OS-thread waiter
  int woken;      // OS-thread waiter flag
  MucCond cond;   // OS-thread waiter condition variable
} MucWaitNode;

static MucWaitNode* g_wait_buckets[MUC_WAIT_BUCKETS];

static unsigned wait_bucket_index(void* address) {
  return (unsigned)((((uintptr_t)address) >> 2) & (MUC_WAIT_BUCKETS - 1u));
}

// A task may resume on a different carrier thread after a context switch; volatile keeps
// the compiler from caching these thread-local values across a switch.
static _Thread_local MucCarrier* volatile tls_carrier = NULL;
static _Thread_local MucTask* volatile tls_current = NULL;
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

void* muc_task_local_get(void) {
  if (!g_runtime.initialized) return NULL;
  MucTask* task = current_task_tls();
  if (task != NULL) return task->local;
  if (is_main_thread_tls()) return g_runtime.root_local;
  return NULL;
}

void muc_task_local_set(void* value) {
  if (!g_runtime.initialized) return;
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

static MucTaskStatus stack_alloc(size_t requested, MucStack* out) {
  const size_t page = platform_page_size();
  if (requested > SIZE_MAX - (page - 1)) return MUC_TASK_ERR_STACK_SIZE;
  const size_t usable = (requested + page - 1) / page * page;
  const size_t guard = page * MUC_TASK_STACK_GUARD_PAGES;
  if (usable > SIZE_MAX - guard) return MUC_TASK_ERR_STACK_SIZE;
  const size_t reserve_size = usable + guard;

#if defined(_WIN32)
  void* base = VirtualAlloc(NULL, reserve_size, MEM_RESERVE, PAGE_NOACCESS);
  if (base == NULL) return MUC_TASK_ERR_OUT_OF_MEMORY;
  void* committed = VirtualAlloc((char*)base + guard, usable, MEM_COMMIT, PAGE_READWRITE);
  if (committed == NULL) {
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
  if (mprotect((char*)base + guard, usable, PROT_READ | PROT_WRITE) != 0) {
    munmap(base, reserve_size);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
#endif
  out->reserve_base = base;
  out->reserve_size = reserve_size;
  out->stack_low = (char*)base + guard;
  out->stack_high = (char*)base + reserve_size;
  out->usable_bytes = usable;
  out->page_size = page;
  return MUC_TASK_OK;
}

static void stack_free(MucStack* stack) {
  if (stack->reserve_base == NULL) return;
#if defined(_WIN32)
  VirtualFree(stack->reserve_base, 0, MEM_RELEASE);
#else
  munmap(stack->reserve_base, stack->reserve_size);
#endif
  memset(stack, 0, sizeof(*stack));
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

static void enqueue_task_locked(MucTask* task) {
  // The root task is pinned to carrier 0 and never enters a shared queue; the carrier-0
  // dispatcher picks it up whenever it is READY.
  if (task == &g_runtime.root_task) return;
  if (current_carrier_tls() != NULL) {
    queue_push_back(&current_carrier_tls()->queue, task);
  } else {
    queue_push_back(&g_runtime.global_queue, task);
  }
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
    ++g_runtime.running_tasks;
  }
  return task;
}

static void wake_waiters_locked(MucTask** waiters) {
  MucTask* task = *waiters;
  *waiters = NULL;
  while (task != NULL) {
    MucTask* next = task->wait_next;
    task->wait_next = NULL;
    if (task->state == MUC_TASK_BLOCKED) {
      task->state = MUC_TASK_READY;
      if (task->running_on == NULL) enqueue_task_locked(task);
    }
    task = next;
  }
}

static int task_finished_locked(const MucTask* task) {
  return task->state == MUC_TASK_DONE && task->running_on == NULL;
}

static void carrier_after_task_locked(MucTask* task) {
  task->running_on = NULL;
  if (g_runtime.running_tasks > 0) --g_runtime.running_tasks;
  if (task->state == MUC_TASK_READY) {
    enqueue_task_locked(task);
  } else if (task->state == MUC_TASK_DONE) {
    wake_waiters_locked(&task->waiters);
  }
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
  task->state = MUC_TASK_DONE;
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

static void carrier_worker_run(MucCarrier* carrier) {
  tls_carrier = carrier;
  tls_current = NULL;
  tls_is_main_thread = 0;
  muc_ctx_root_init(&carrier->root_context);

  mutex_lock(&g_runtime.lock);
  for (;;) {
    MucTask* next = NULL;
    while (!g_runtime.shutting_down &&
           (next = carrier_take_task_locked(carrier)) == NULL) {
      carrier->sleeping = 1;
      cond_wait(&g_runtime.work_cond, &g_runtime.lock);
      carrier->sleeping = 0;
    }
    if (next == NULL) {
      mutex_unlock(&g_runtime.lock);
      break;
    }
    tls_current = next;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&carrier->root_context, &next->context);
    tls_current = NULL;
    mutex_lock(&g_runtime.lock);
    carrier_after_task_locked(next);
    cond_broadcast(&g_runtime.work_cond);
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
    if (g_runtime.running_tasks > 0) --g_runtime.running_tasks;
  }
  for (;;) {
    MucTask* next = NULL;
    while (!g_runtime.shutting_down &&
           (next = carrier_take_task_locked(carrier)) == NULL) {
      if (root->state == MUC_TASK_READY) {
        root->state = MUC_TASK_RUNNING;
        root->running_on = carrier;
        ++g_runtime.running_tasks;
        next = root;
        break;
      }
      carrier->sleeping = 1;
      cond_wait(&g_runtime.work_cond, &g_runtime.lock);
      carrier->sleeping = 0;
    }
    if (next == NULL) {
      mutex_unlock(&g_runtime.lock);
      runtime_abort("carrier 0 dispatcher stopped unexpectedly");
    }
    tls_current = next;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&carrier->root_context, &next->context);
    tls_current = NULL;
    mutex_lock(&g_runtime.lock);
    carrier_after_task_locked(next);
    cond_broadcast(&g_runtime.work_cond);
  }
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
  memset(g_wait_buckets, 0, sizeof(g_wait_buckets));
  if (!mutex_init(&g_runtime.lock)) return MUC_TASK_ERR_OUT_OF_MEMORY;
  if (!cond_init(&g_runtime.work_cond)) {
    mutex_destroy(&g_runtime.lock);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
  const size_t carrier_count = resolved.carrier_count == 0
                                   ? hardware_carrier_count()
                                   : resolved.carrier_count;
  g_runtime.carriers =
      (MucCarrier*)calloc(carrier_count, sizeof(MucCarrier));
  if (g_runtime.carriers == NULL) {
    cond_destroy(&g_runtime.work_cond);
    mutex_destroy(&g_runtime.lock);
    return MUC_TASK_ERR_OUT_OF_MEMORY;
  }
  g_runtime.carrier_count = carrier_count;
  g_runtime.next_task_id = 2;
  g_runtime.root_task_id = 1;
  g_runtime.default_stack_bytes =
      resolved.default_stack_bytes == 0 ? MUC_TASK_DEFAULT_STACK_BYTES
                                        : resolved.default_stack_bytes;
  for (size_t i = 0; i < carrier_count; ++i) {
    g_runtime.carriers[i].index = i;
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
    root->stack.stack_low = stack_limit;
    root->stack.stack_high = stack_base;
    if (stack_base != NULL && stack_limit != NULL) {
      root->stack.usable_bytes = (size_t)((char*)stack_base - (char*)stack_limit);
    }
    root->context.stack_base = stack_base;
    root->context.stack_limit = stack_limit;
    root->context.deallocation = stack_deallocation;
    root->context.sp = NULL;
  }
  {
    MucStack dispatch;
    memset(&dispatch, 0, sizeof(dispatch));
    const MucTaskStatus dispatch_status =
        stack_alloc(MUC_TASK_DISPATCH_STACK_BYTES, &dispatch);
    if (dispatch_status != MUC_TASK_OK) {
      cond_destroy(&g_runtime.work_cond);
      mutex_destroy(&g_runtime.lock);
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

  for (size_t i = 1; i < carrier_count; ++i) {
    if (!thread_create(&g_runtime.carriers[i].thread, &g_runtime.carriers[i])) {
      mutex_lock(&g_runtime.lock);
      g_runtime.shutting_down = 1;
      cond_broadcast(&g_runtime.work_cond);
      mutex_unlock(&g_runtime.lock);
      for (size_t j = 1; j < i; ++j) {
        thread_join(&g_runtime.carriers[j].thread);
      }
      stack_free(&g_runtime.root_dispatch_stack);
      cond_destroy(&g_runtime.work_cond);
      mutex_destroy(&g_runtime.lock);
      free(g_runtime.carriers);
      memset(&g_runtime, 0, sizeof(g_runtime));
      tls_carrier = NULL;
      tls_current = NULL;
      tls_is_main_thread = 0;
      return MUC_TASK_ERR_OUT_OF_MEMORY;
    }
    g_runtime.carriers[i].thread_started = 1;
  }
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
  cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
  for (size_t i = 1; i < g_runtime.carrier_count; ++i) {
    if (g_runtime.carriers[i].thread_started) {
      thread_join(&g_runtime.carriers[i].thread);
      g_runtime.carriers[i].thread_started = 0;
    }
  }
  if (g_runtime.root_dispatch_stack.reserve_base != NULL) {
    stack_free(&g_runtime.root_dispatch_stack);
  }
  cond_destroy(&g_runtime.work_cond);
  mutex_destroy(&g_runtime.lock);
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
  enqueue_task_locked(task);
  cond_broadcast(&g_runtime.work_cond);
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
  }
  MucTaskStatus result = MUC_TASK_OK;
  for (size_t i = 0; i < list->count; ++i) {
    if (result != MUC_TASK_OK) {
      (void)muc_task_join(list->tasks[i], NULL);
      continue;
    }
    MucTaskException exception = {NULL, NULL};
    const MucTaskStatus status =
        muc_task_join(list->tasks[i], out_exception != NULL ? &exception : NULL);
    if (status != MUC_TASK_OK) {
      result = status;
      continue;
    }
    if (out_exception != NULL && out_exception->type_descriptor == NULL &&
        exception.type_descriptor != NULL) {
      *out_exception = exception;
    }
  }
  free(list->tasks);
  free(list);
  return result;
}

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
      cond_wait(&g_runtime.work_cond, &g_runtime.lock);
      continue;
    }
    tls_current = next;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&carrier->root_context, &next->context);
    tls_current = NULL;
    mutex_lock(&g_runtime.lock);
    carrier_after_task_locked(next);
    cond_broadcast(&g_runtime.work_cond);
  }
  mutex_unlock(&g_runtime.lock);
  return MUC_TASK_OK;
}

MucTaskStatus muc_task_join(MucTask* task, MucTaskException* out_exception) {
  if (!g_runtime.initialized) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (task == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (task == current_task_tls()) return MUC_TASK_ERR_BUSY;
  check_no_yield_locked();
  if (out_exception != NULL) {
    out_exception->type_descriptor = NULL;
    out_exception->payload = NULL;
  }

  bool lock_held = false;
  if (tls_current == NULL) {
    if (!is_main_thread_tls()) return MUC_TASK_ERR_INVALID_ARGUMENT;
    const MucTaskStatus status = run_main_until_done(task);
    if (status != MUC_TASK_OK) return status;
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
    }
    task->exception_present = 0;
    task->exception_type = NULL;
    task->exception_payload = NULL;
  }
  if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
  mutex_unlock(&g_runtime.lock);
  stack_free(&task->stack);
  free(task);
  return MUC_TASK_OK;
}

void muc_task_yield(void) {
  if (!g_runtime.initialized) return;
  check_no_yield_locked();
  MucTask* current = current_task_tls();
  if (current != NULL) {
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
  mutex_lock(&g_runtime.lock);
  carrier_after_task_locked(next);
  cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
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

void muc_task_set_exception(const void* type_descriptor, void* payload) {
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
  mutex_unlock(&g_runtime.lock);
}

int muc_task_current_stack_bounds(void** out_low, void** out_high) {
  if (!g_runtime.initialized || tls_current == NULL) {
    if (out_low != NULL) *out_low = NULL;
    if (out_high != NULL) *out_high = NULL;
    return 0;
  }
  if (out_low != NULL) *out_low = current_task_tls()->stack.stack_low;
  if (out_high != NULL) *out_high = current_task_tls()->stack.stack_high;
  return 1;
}

static uintptr_t current_stack_pointer_estimate(void) {
  volatile char marker = 0;
  return (uintptr_t)&marker;
}

size_t muc_task_current_stack_remaining(void) {
  if (!g_runtime.initialized || tls_current == NULL) return 0;
  const uintptr_t sp = current_stack_pointer_estimate();
  const uintptr_t limit = (uintptr_t)current_task_tls()->stack.stack_low;
  return sp > limit ? (size_t)(sp - limit) : 0;
}

void muc_task_stack_check(void) {
  if (!g_runtime.initialized || tls_current == NULL) return;
  const uintptr_t sp = current_stack_pointer_estimate();
  const uintptr_t limit = (uintptr_t)current_task_tls()->stack.stack_low;
  if (sp < limit + MUC_TASK_STACK_CHECK_MARGIN_BYTES) {
    fprintf(stderr, "muc: task stack overflow (task %llu)\n",
            (unsigned long long)current_task_tls()->id);
    fflush(stderr);
    abort();
  }
}

static void park_current_locked(MucTask** waiters) {
  MucTask* self = current_task_tls();
  if (self == NULL || tls_carrier == NULL) {
    runtime_abort("blocking synchronization called outside a task");
  }
  check_no_yield_locked();
  self->state = MUC_TASK_BLOCKED;
  self->wait_next = *waiters;
  *waiters = self;
  mutex_unlock(&g_runtime.lock);
  muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
  mutex_lock(&g_runtime.lock);
}

static void wake_one_locked(MucTask** waiters) {
  MucTask* task = *waiters;
  if (task == NULL) return;
  *waiters = task->wait_next;
  task->wait_next = NULL;
  if (task->state == MUC_TASK_BLOCKED) {
    task->state = MUC_TASK_READY;
    if (task->running_on == NULL) enqueue_task_locked(task);
  }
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
  cond_broadcast(&g_runtime.work_cond);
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
  if (self == NULL || tls_carrier == NULL) {
    mutex_unlock(&g_runtime.lock);
    runtime_abort("condvar wait outside a task");
  }
  check_no_yield_locked();
  mutex->locked = 0;
  mutex->owner = 0;
  wake_one_locked(&mutex->waiters);
  self->state = MUC_TASK_BLOCKED;
  self->wait_next = condvar->waiters;
  condvar->waiters = self;
  cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
  muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
  mutex_lock(&g_runtime.lock);
  while (mutex->locked) park_current_locked(&mutex->waiters);
  mutex->locked = 1;
  mutex->owner = muc_task_current_id();
  mutex_unlock(&g_runtime.lock);
}

void muc_task_condvar_signal(MucTaskCondvar* condvar) {
  if (condvar == NULL) return;
  mutex_lock(&g_runtime.lock);
  wake_one_locked(&condvar->waiters);
  cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
}

void muc_task_condvar_broadcast(MucTaskCondvar* condvar) {
  if (condvar == NULL) return;
  mutex_lock(&g_runtime.lock);
  wake_waiters_locked(&condvar->waiters);
  cond_broadcast(&g_runtime.work_cond);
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
  cond_broadcast(&g_runtime.work_cond);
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
    cond_broadcast(&g_runtime.work_cond);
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
  cond_broadcast(&g_runtime.work_cond);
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
    cond_broadcast(&g_runtime.work_cond);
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
  cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
}

MucWaitStatus muc_rt_wait32(void* address, uint32_t expected, int64_t timeout_ns) {
  if (address == NULL || (((uintptr_t)address) & 3u) != 0) return MUC_WAIT_INVALID;
  if (timeout_ns >= 0) return MUC_WAIT_INVALID;
  uint32_t* word = (uint32_t*)address;
  if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) return MUC_WAIT_OK;
  check_no_yield_locked();
  if (!g_runtime.initialized) {
    // A lock/condvar outside any task triggers the same lazy initialization a first
    // spawn would; std.sync programs without tasks still get a usable wait table.
    if (muc_task_runtime_init() != MUC_TASK_OK) return MUC_WAIT_INVALID;
  }
  const unsigned bucket = wait_bucket_index(address);
  MucTask* self = current_task_tls();
  if (self != NULL && tls_carrier != NULL) {
    MucWaitNode node;
    node.next = NULL;
    node.task = self;
    node.woken = 0;
    mutex_lock(&g_runtime.lock);
    if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) {
      mutex_unlock(&g_runtime.lock);
      return MUC_WAIT_OK;
    }
    node.next = g_wait_buckets[bucket];
    g_wait_buckets[bucket] = &node;
    check_no_yield_locked();
    self->state = MUC_TASK_BLOCKED;
    mutex_unlock(&g_runtime.lock);
    muc_ctx_switch(&self->context, &current_carrier_tls()->root_context);
    return MUC_WAIT_OK;
  }
  // Plain OS thread (or the main thread before it becomes a root task): block on a
  // per-waiter condition variable while releasing the wait-table lock.
  MucWaitNode node;
  node.next = NULL;
  node.task = NULL;
  node.woken = 0;
  if (!cond_init(&node.cond)) return MUC_WAIT_INVALID;
  mutex_lock(&g_runtime.lock);
  if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) {
    mutex_unlock(&g_runtime.lock);
    cond_destroy(&node.cond);
    return MUC_WAIT_OK;
  }
  node.next = g_wait_buckets[bucket];
  g_wait_buckets[bucket] = &node;
  while (!node.woken) cond_wait(&node.cond, &g_runtime.lock);
  mutex_unlock(&g_runtime.lock);
  cond_destroy(&node.cond);
  return MUC_WAIT_OK;
}

void muc_rt_wake32(void* address, int32_t count) {
  if (address == NULL || (((uintptr_t)address) & 3u) != 0 || count == 0) return;
  if (!g_runtime.initialized) return;
  const unsigned bucket = wait_bucket_index(address);
  int woken_tasks = 0;
  mutex_lock(&g_runtime.lock);
  MucWaitNode** link = &g_wait_buckets[bucket];
  int32_t woken = 0;
  while (*link != NULL && (count < 0 || woken < count)) {
    MucWaitNode* node = *link;
    *link = node->next;
    node->next = NULL;
    ++woken;
    if (node->task != NULL) {
      MucTask* task = node->task;
      if (task->state == MUC_TASK_BLOCKED) {
        task->state = MUC_TASK_READY;
        if (task->running_on == NULL) enqueue_task_locked(task);
        ++woken_tasks;
      }
    } else {
      node->woken = 1;
      cond_broadcast(&node->cond);
    }
  }
  if (woken_tasks > 0) cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
}

