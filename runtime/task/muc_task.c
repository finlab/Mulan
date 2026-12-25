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
#define MUC_TASK_STACK_CHECK_MARGIN_BYTES (32u * 1024u)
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

#if defined(_WIN32)
typedef CRITICAL_SECTION MucMutex;
typedef CONDITION_VARIABLE MucCond;
typedef HANDLE MucThread;
#else
typedef pthread_mutex_t MucMutex;
typedef pthread_cond_t MucCond;
typedef pthread_t MucThread;
#endif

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
  void (*exception_drop)(void*);
  int lock_depth;
  void* local;
  int thread_root;            // 1 for an OS-thread root task (never carrier-scheduled)
  MucCond* thread_wait_cond;  // non-null while a thread-root task blocks on a wait list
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
#if defined(_WIN32)
  PVOID stack_guard_handler;
#endif
} MucRuntime;

static MucRuntime g_runtime;
static _Thread_local MucTask* volatile tls_current = NULL;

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
    const MucStack* stack = &tls_current->stack;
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
  uint32_t finished;  // atomic; also the wait32 word for join
} MucOsThread;

// Address-keyed wait table for `muc_rt_wait32`/`muc_rt_wake32`. Buckets are protected
// by g_runtime.lock. Wait nodes live on the waiting task's fiber stack (stable across
// suspension) or on the waiting OS thread's stack; wake unlinks them before returning.
#define MUC_WAIT_BUCKETS 64u
typedef struct MucWaitNode {
  struct MucWaitNode* next;
  struct MucWaitNode* prev;
  void* address;  // exact wait word (buckets may hold several addresses)
  MucTask* task;  // non-NULL for a fiber task waiter, NULL for an OS-thread waiter
  int woken;      // OS-thread waiter flag
  MucCond cond;   // OS-thread waiter condition variable
} MucWaitNode;

static MucWaitNode* g_wait_buckets[MUC_WAIT_BUCKETS];
static MucWaitNode* g_wait_bucket_tails[MUC_WAIT_BUCKETS];

// Releases one boundary exception record's payload outside the scheduler lock. The drop
// hook is the dynamic class drop function captured at the task boundary.
static void release_exception_record(void* payload, void (*drop)(void*)) {
  if (payload == NULL || drop == NULL) return;
  drop(payload);
}

static void wait_bucket_append_locked(unsigned bucket, MucWaitNode* node) {
  node->next = NULL;
  node->prev = g_wait_bucket_tails[bucket];
  if (node->prev != NULL) {
    node->prev->next = node;
  } else {
    g_wait_buckets[bucket] = node;
  }
  g_wait_bucket_tails[bucket] = node;
}

static unsigned wait_bucket_index(void* address) {
  return (unsigned)((((uintptr_t)address) >> 2) & (MUC_WAIT_BUCKETS - 1u));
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

static void wake_task_locked(MucTask* task) {
  if (task->state != MUC_TASK_BLOCKED) return;
  task->state = MUC_TASK_READY;
  if (task->thread_root) {
    // OS-thread root tasks cannot re-enter the carrier queues: block the thread on its
    // stack-local condition variable instead.
    if (task->thread_wait_cond != NULL) cond_broadcast(task->thread_wait_cond);
    return;
  }
  if (task->running_on == NULL) enqueue_task_locked(task);
}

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

static void os_thread_main(MucOsThread* handle) {
  tls_carrier = NULL;
  tls_is_main_thread = 0;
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
  if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
  __atomic_store_n(&handle->finished, 1u, __ATOMIC_RELEASE);
  cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
  muc_rt_wake32(&handle->finished, -1);
  tls_current = NULL;
}

#if defined(_WIN32)
static DWORD WINAPI os_thread_entry(LPVOID argument) {
  os_thread_main((MucOsThread*)argument);
  return 0;
}
static int os_thread_create(MucThread* thread, MucOsThread* handle) {
  *thread = CreateThread(NULL, 0, os_thread_entry, handle, 0, NULL);
  return *thread != NULL;
}
#else
static void* os_thread_entry(void* argument) {
  os_thread_main((MucOsThread*)argument);
  return NULL;
}
static int os_thread_create(MucThread* thread, MucOsThread* handle) {
  return pthread_create(thread, NULL, os_thread_entry, handle) == 0;
}
#endif

void* muc_rt_thread_spawn(MucThreadEntry entry, void* argument, void (*release)(void*)) {
  if (entry == NULL) return NULL;
  if (!g_runtime.initialized) {
    if (muc_task_runtime_init() != MUC_TASK_OK) return NULL;
  }
  MucOsThread* handle = (MucOsThread*)calloc(1, sizeof(*handle));
  if (handle == NULL) return NULL;
  handle->entry = entry;
  handle->argument = argument;
  handle->argument_release = release;
  handle->root_task.state = MUC_TASK_RUNNING;
  handle->root_task.thread_root = 1;
  mutex_lock(&g_runtime.lock);
  handle->root_task.id = g_runtime.next_task_id++;
  ++g_runtime.live_tasks;
  mutex_unlock(&g_runtime.lock);
  if (!os_thread_create(&handle->thread, handle)) {
    mutex_lock(&g_runtime.lock);
    if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
    mutex_unlock(&g_runtime.lock);
    free(handle);
    return NULL;
  }
  return handle;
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
  thread_join(&handle->thread);
  MucTask* root = &handle->root_task;
  if (root->exception_present) {
    if (out_type != NULL) *out_type = root->exception_type;
    if (out_payload != NULL) *out_payload = root->exception_payload;
    if (out_drop != NULL) *out_drop = root->exception_drop;
    root->exception_present = 0;
    root->exception_type = NULL;
    root->exception_payload = NULL;
    root->exception_drop = NULL;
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
  memset(g_wait_bucket_tails, 0, sizeof(g_wait_bucket_tails));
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
#if defined(_WIN32)
  g_runtime.stack_guard_handler =
      AddVectoredExceptionHandler(1, task_stack_guard_handler);
#endif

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
#if defined(_WIN32)
  if (g_runtime.stack_guard_handler != NULL) {
    RemoveVectoredExceptionHandler(g_runtime.stack_guard_handler);
    g_runtime.stack_guard_handler = NULL;
  }
#endif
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
    // Thread root task (`std.thread`): it has no carrier context to switch back to and must
    // never enter the shared ready queues, so block the OS thread until the target finishes.
    // Carrier loops broadcast `work_cond` whenever a task completes.
    mutex_lock(&g_runtime.lock);
    while (!task_finished_locked(task)) {
      cond_wait(&g_runtime.work_cond, &g_runtime.lock);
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

// Descriptor queries live in the always-linked task runtime so pending/none builds can
// inspect aggregated Error values without pulling in the unwinding runtime. The
// descriptor prefix is shared with compiler-emitted EH metadata: uint64 magic, then name.
const char* muc_rt_descriptor_name(const void* type_descriptor) {
  const char* name = NULL;
  if (type_descriptor != NULL) {
    memcpy(&name, (const unsigned char*)type_descriptor + sizeof(uint64_t), sizeof(name));
  }
  return (name != NULL) ? name : "";
}

uint64_t muc_rt_descriptor_name_len(const void* type_descriptor) {
  return (uint64_t)strlen(muc_rt_descriptor_name(type_descriptor));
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

void muc_task_stack_check(void) {
  if (!g_runtime.initialized || tls_current == NULL) return;
  MucTask* current = current_task_tls();
#if defined(_WIN32)
  // Root OS stacks grow on demand; their TEB limit cached at initialization is not a
  // fixed lower bound. Guard-page/STACK_OVERFLOW faults cover those roots instead.
  if (current == &g_runtime.root_task || current->thread_root) return;
#endif
  const uintptr_t sp = current_stack_pointer_estimate();
  const uintptr_t limit = (uintptr_t)current->stack.stack_low;
  if (sp < limit + MUC_TASK_STACK_CHECK_MARGIN_BYTES) {
    fprintf(stderr, "muc: task stack overflow (task %llu)\n",
            (unsigned long long)current->id);
    fflush(stderr);
    abort();
  }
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
    cond_broadcast(&g_runtime.work_cond);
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
    cond_broadcast(&g_runtime.work_cond);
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
    node.address = address;
    node.task = self;
    node.woken = 0;
    mutex_lock(&g_runtime.lock);
    if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) {
      mutex_unlock(&g_runtime.lock);
      return MUC_WAIT_OK;
    }
    wait_bucket_append_locked(bucket, &node);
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
  node.address = address;
  node.task = NULL;
  node.woken = 0;
  if (!cond_init(&node.cond)) return MUC_WAIT_INVALID;
  mutex_lock(&g_runtime.lock);
  if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) {
    mutex_unlock(&g_runtime.lock);
    cond_destroy(&node.cond);
    return MUC_WAIT_OK;
  }
  wait_bucket_append_locked(bucket, &node);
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
  int32_t woken = 0;
  MucWaitNode* node = g_wait_buckets[bucket];
  while (node != NULL && (count < 0 || woken < count)) {
    MucWaitNode* next = node->next;
    if (node->address == address) {
      if (node->prev != NULL) {
        node->prev->next = node->next;
      } else {
        g_wait_buckets[bucket] = node->next;
      }
      if (node->next != NULL) {
        node->next->prev = node->prev;
      } else {
        g_wait_bucket_tails[bucket] = node->prev;
      }
      node->next = NULL;
      node->prev = NULL;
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
    node = next;
  }
  if (woken_tasks > 0) cond_broadcast(&g_runtime.work_cond);
  mutex_unlock(&g_runtime.lock);
}
