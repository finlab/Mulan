// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      task runtime Phase 0: stack allocator, single-carrier scheduler, trampoline
// not:       platform context switch assembly (muc_context_x86_64.S)
// pass:      runtime
// concept:   task runtime

#include "muc_task.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "muc_context.h"

#if defined(_WIN32)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

#define MUC_TASK_STACK_GUARD_PAGES 1u
#define MUC_TASK_STACK_CHECK_MARGIN_BYTES 4096u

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

struct MucTask {
  MucContext context;
  MucStack stack;
  MucTaskEntry entry;
  void* argument;
  uint64_t id;
  MucTaskState state;
  MucTask* ready_next;
  MucTask* wait_next;  // intrusive link while blocked on a join target
  MucTask* waiters;    // tasks blocked in join on this task
  int exception_present;
  const void* exception_type;
  void* exception_payload;
};

typedef struct MucRuntime {
  int initialized;
  uint64_t next_task_id;
  uint64_t root_task_id;
  MucContext root_context;
  MucTask* current;
  MucTask* ready_head;
  MucTask* ready_tail;
  size_t live_tasks;
} MucRuntime;

static MucRuntime g_runtime;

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

static void ready_push(MucTask* task) {
  task->ready_next = NULL;
  if (g_runtime.ready_tail != NULL) {
    g_runtime.ready_tail->ready_next = task;
  } else {
    g_runtime.ready_head = task;
  }
  g_runtime.ready_tail = task;
}

static MucTask* ready_pop(void) {
  MucTask* task = g_runtime.ready_head;
  if (task == NULL) return NULL;
  g_runtime.ready_head = task->ready_next;
  if (g_runtime.ready_head == NULL) g_runtime.ready_tail = NULL;
  task->ready_next = NULL;
  return task;
}

static void wake_waiters(MucTask* task) {
  MucTask* waiter = task->waiters;
  task->waiters = NULL;
  while (waiter != NULL) {
    MucTask* next = waiter->wait_next;
    waiter->wait_next = NULL;
    waiter->state = MUC_TASK_READY;
    ready_push(waiter);
    waiter = next;
  }
}

static _Noreturn void runtime_abort(const char* message) {
  fprintf(stderr, "muc: task runtime: %s\n", message);
  fflush(stderr);
  abort();
}

void muc_ctx_prepare(MucContext* context, void* stack_top, void* stack_base,
                     void* stack_limit, void* deallocation, void (*entry)(void)) {
  context->stack_base = stack_base;
  context->stack_limit = stack_limit;
  context->deallocation = deallocation;
#if defined(_WIN32)
  // Saved frame shape (see muc_context_x86_64.S): 176 bytes of XMM6-XMM15 + MXCSR +
  // FCW, 64 bytes of GPRs, one return slot, and one fake caller-return slot. The entry
  // RSP leaves 32 bytes of Windows shadow space above the return slot.
  uint8_t* frame = (uint8_t*)stack_top - 288;
  memset(frame, 0, 256);
  *(uint32_t*)(frame + 160) = 0x1F80u;
  *(uint16_t*)(frame + 164) = 0x037Fu;
  memcpy(frame + 240, &entry, sizeof(entry));
  context->sp = frame;
#else
  // System V frame: 16 bytes of MXCSR + FCW, 48 bytes of GPRs, return slot, fake
  // caller-return slot.
  uint8_t* frame = (uint8_t*)stack_top - 80;
  memset(frame, 0, 80);
  *(uint32_t*)(frame + 0) = 0x1F80u;
  *(uint16_t*)(frame + 4) = 0x037Fu;
  memcpy(frame + 64, &entry, sizeof(entry));
  context->sp = frame;
#endif
}

static _Noreturn void muc_task_trampoline(void) {
  MucTask* task = g_runtime.current;
  if (task == NULL) runtime_abort("task trampoline entered without a current task");
  task->entry(task->argument);
  task->state = MUC_TASK_DONE;
  wake_waiters(task);
  muc_ctx_switch(&task->context, &g_runtime.root_context);
  runtime_abort("finished task resumed after switching to the root context");
}

MucTaskStatus muc_task_runtime_init(void) {
  if (g_runtime.initialized) return MUC_TASK_OK;
  memset(&g_runtime, 0, sizeof(g_runtime));
  g_runtime.next_task_id = 2;
  g_runtime.root_task_id = 1;
  memset(&g_runtime.root_context, 0, sizeof(g_runtime.root_context));
  muc_ctx_root_init(&g_runtime.root_context);
  g_runtime.initialized = 1;
  return MUC_TASK_OK;
}

void muc_task_runtime_shutdown(void) {
  if (!g_runtime.initialized) return;
  if (g_runtime.current != NULL || g_runtime.ready_head != NULL ||
      g_runtime.live_tasks != 0) {
    runtime_abort("shutdown called with unjoined tasks");
  }
  memset(&g_runtime, 0, sizeof(g_runtime));
}

int muc_task_runtime_is_initialized(void) { return g_runtime.initialized; }

MucTaskStatus muc_task_spawn(MucTaskEntry entry, void* argument, size_t stack_bytes,
                             MucTask** out_task) {
  if (out_task != NULL) *out_task = NULL;
  if (entry == NULL || out_task == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (!g_runtime.initialized) {
    const MucTaskStatus status = muc_task_runtime_init();
    if (status != MUC_TASK_OK) return status;
  }
  size_t requested = stack_bytes;
  if (requested == 0) requested = MUC_TASK_DEFAULT_STACK_BYTES;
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
  task->id = g_runtime.next_task_id++;
  task->state = MUC_TASK_READY;
  memset(&task->context, 0, sizeof(task->context));
  muc_ctx_prepare(&task->context, task->stack.stack_high, task->stack.stack_high,
                  task->stack.stack_low, task->stack.reserve_base, muc_task_trampoline);
  ++g_runtime.live_tasks;
  ready_push(task);
  *out_task = task;
  return MUC_TASK_OK;
}

static MucTaskStatus run_root_until_done(MucTask* target) {
  while (target->state != MUC_TASK_DONE) {
    MucTask* next = ready_pop();
    if (next == NULL) return MUC_TASK_ERR_DEADLOCK;
    g_runtime.current = next;
    next->state = MUC_TASK_RUNNING;
    muc_ctx_switch(&g_runtime.root_context, &next->context);
    g_runtime.current = NULL;
  }
  return MUC_TASK_OK;
}

MucTaskStatus muc_task_join(MucTask* task, MucTaskException* out_exception) {
  if (!g_runtime.initialized) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (task == NULL) return MUC_TASK_ERR_INVALID_ARGUMENT;
  if (task == g_runtime.current) return MUC_TASK_ERR_BUSY;
  if (out_exception != NULL) {
    out_exception->type_descriptor = NULL;
    out_exception->payload = NULL;
  }

  if (g_runtime.current == NULL) {
    const MucTaskStatus status = run_root_until_done(task);
    if (status != MUC_TASK_OK) return status;
  } else {
    MucTask* self = g_runtime.current;
    while (task->state != MUC_TASK_DONE) {
      self->state = MUC_TASK_BLOCKED;
      self->wait_next = task->waiters;
      task->waiters = self;
      muc_ctx_switch(&self->context, &g_runtime.root_context);
      self = g_runtime.current;
      if (self == NULL) return MUC_TASK_ERR_DEADLOCK;
    }
  }

  if (task->exception_present) {
    if (out_exception != NULL) {
      out_exception->type_descriptor = task->exception_type;
      out_exception->payload = task->exception_payload;
    }
    task->exception_present = 0;
    task->exception_type = NULL;
    task->exception_payload = NULL;
  }
  stack_free(&task->stack);
  free(task);
  if (g_runtime.live_tasks > 0) --g_runtime.live_tasks;
  return MUC_TASK_OK;
}

void muc_task_yield(void) {
  if (!g_runtime.initialized) return;
  MucTask* current = g_runtime.current;
  if (current != NULL) {
    current->state = MUC_TASK_READY;
    ready_push(current);
    muc_ctx_switch(&current->context, &g_runtime.root_context);
    return;
  }
  // Root context: run one ready slice so a direct `yield` still makes progress.
  MucTask* next = ready_pop();
  if (next == NULL) return;
  g_runtime.current = next;
  next->state = MUC_TASK_RUNNING;
  muc_ctx_switch(&g_runtime.root_context, &next->context);
  g_runtime.current = NULL;
}

MucTask* muc_task_current(void) { return g_runtime.current; }

uint64_t muc_task_current_id(void) {
  if (g_runtime.current != NULL) return g_runtime.current->id;
  return g_runtime.initialized ? g_runtime.root_task_id : 0;
}

void muc_task_set_exception(const void* type_descriptor, void* payload) {
  if (!g_runtime.initialized || g_runtime.current == NULL) {
    runtime_abort("boundary exception captured outside a task");
  }
  MucTask* task = g_runtime.current;
  if (task->exception_present) {
    runtime_abort("task boundary captured more than one exception");
  }
  task->exception_present = 1;
  task->exception_type = type_descriptor;
  task->exception_payload = payload;
}

int muc_task_current_stack_bounds(void** out_low, void** out_high) {
  if (!g_runtime.initialized || g_runtime.current == NULL) {
    if (out_low != NULL) *out_low = NULL;
    if (out_high != NULL) *out_high = NULL;
    return 0;
  }
  if (out_low != NULL) *out_low = g_runtime.current->stack.stack_low;
  if (out_high != NULL) *out_high = g_runtime.current->stack.stack_high;
  return 1;
}

static uintptr_t current_stack_pointer_estimate(void) {
  volatile char marker = 0;
  return (uintptr_t)&marker;
}

size_t muc_task_current_stack_remaining(void) {
  if (!g_runtime.initialized || g_runtime.current == NULL) return 0;
  const uintptr_t sp = current_stack_pointer_estimate();
  const uintptr_t limit = (uintptr_t)g_runtime.current->stack.stack_low;
  return sp > limit ? (size_t)(sp - limit) : 0;
}

void muc_task_stack_check(void) {
  if (!g_runtime.initialized || g_runtime.current == NULL) return;
  const uintptr_t sp = current_stack_pointer_estimate();
  const uintptr_t limit = (uintptr_t)g_runtime.current->stack.stack_low;
  if (sp < limit + MUC_TASK_STACK_CHECK_MARGIN_BYTES) {
    fprintf(stderr, "muc: task stack overflow (task %llu)\n",
            (unsigned long long)g_runtime.current->id);
    fflush(stderr);
    abort();
  }
}
