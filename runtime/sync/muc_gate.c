#include "muc_gate.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef MUC_TASK_RUNTIME
#include "muc_task.h"
#include "muc_task_sync.h"
#elif defined(MUC_TASK_DEBUG)
static _Thread_local int gate_lock_depth = 0;
#endif

#ifndef MUC_TASK_RUNTIME
void muc_task_yield(void) {
#ifdef MUC_TASK_DEBUG
  if (gate_lock_depth > 0) {
    fprintf(stderr, "muc: task runtime: yield inside shared class lock\n");
    fflush(stderr);
    abort();
  }
#endif
}
#endif

#if defined(_WIN32)

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifndef MUC_TASK_RUNTIME
static uint64_t platform_thread_id(void) {
  return (uint64_t)GetCurrentThreadId();
}
#endif

static void* gate_load_slot(void** slot) {
  return InterlockedCompareExchangePointer((PVOID volatile*)slot, NULL, NULL);
}

static int gate_store_if_empty(void** slot, void* gate) {
  return InterlockedCompareExchangePointer((PVOID volatile*)slot, gate, NULL) == NULL;
}

#else

#include <pthread.h>

#ifndef MUC_TASK_RUNTIME
static uint64_t platform_thread_id(void) {
  return (uint64_t)(uintptr_t)pthread_self();
}
#endif

static void* gate_load_slot(void** slot) {
  return __atomic_load_n(slot, __ATOMIC_ACQUIRE);
}

static int gate_store_if_empty(void** slot, void* gate) {
  void* expected = NULL;
  return __atomic_compare_exchange_n(slot, &expected, gate, 0, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE);
}

#endif

#ifdef MUC_TASK_RUNTIME

typedef struct MucGate {
  MucTaskMutex mutex;
  MucTaskCondvar cv;
  uint64_t owner;
  uint32_t depth;
} MucGate;

static void gate_ensure_task_runtime(void) {
  if (!muc_task_runtime_is_initialized()) {
    if (muc_task_runtime_init() != MUC_TASK_OK) abort();
  }
}

static int gate_init(MucGate* gate) {
  gate->owner = 0;
  gate->depth = 0;
  muc_task_mutex_init(&gate->mutex);
  muc_task_condvar_init(&gate->cv);
  return 1;
}

static void gate_destroy(MucGate* gate) { free(gate); }

static void gate_lock(MucGate* gate, uint64_t owner) {
  gate_ensure_task_runtime();
  muc_task_mutex_lock(&gate->mutex);
  while (gate->owner != 0 && gate->owner != owner) {
    muc_task_condvar_wait(&gate->cv, &gate->mutex);
  }
  if (gate->owner == owner) {
    ++gate->depth;
  } else {
    gate->owner = owner;
    gate->depth = 1;
  }
  muc_task_mutex_unlock(&gate->mutex);
  // The preemption-disabled contract (runtime-abi §8.3) applies in release builds too:
  // lock{} must keep lock_depth raised while the user critical section runs.
  muc_task_lock_enter();
}

static void gate_unlock(MucGate* gate, uint64_t owner) {
  /* The user critical section ends before gate bookkeeping can park on its mutex. */
  muc_task_lock_leave();
  gate_ensure_task_runtime();
  muc_task_mutex_lock(&gate->mutex);
  if (gate->owner == owner && gate->depth != 0) {
    --gate->depth;
    if (gate->depth == 0) {
      gate->owner = 0;
      muc_task_condvar_broadcast(&gate->cv);
    }
  }
  muc_task_mutex_unlock(&gate->mutex);
}

#elif defined(_WIN32)

typedef struct MucGate {
  SRWLOCK lock;
  CONDITION_VARIABLE cv;
  uint64_t owner;
  uint32_t depth;
} MucGate;

static int gate_init(MucGate* gate) {
  InitializeSRWLock(&gate->lock);
  InitializeConditionVariable(&gate->cv);
  gate->owner = 0;
  gate->depth = 0;
  return 1;
}

static void gate_destroy(MucGate* gate) {
  /* SRWLOCK/CONDITION_VARIABLE need no explicit destruction. */
  free(gate);
}

static void gate_lock(MucGate* gate, uint64_t owner) {
  AcquireSRWLockExclusive(&gate->lock);
  while (gate->owner != 0 && gate->owner != owner) {
    SleepConditionVariableSRW(&gate->cv, &gate->lock, INFINITE, 0);
  }
  if (gate->owner == owner) {
    ++gate->depth;
  } else {
    gate->owner = owner;
    gate->depth = 1;
  }
  ReleaseSRWLockExclusive(&gate->lock);
#ifdef MUC_TASK_DEBUG
  ++gate_lock_depth;
#endif
}

static void gate_unlock(MucGate* gate, uint64_t owner) {
#ifdef MUC_TASK_DEBUG
  if (gate_lock_depth > 0) --gate_lock_depth;
#endif
  AcquireSRWLockExclusive(&gate->lock);
  if (gate->owner == owner && gate->depth != 0) {
    --gate->depth;
    if (gate->depth == 0) {
      gate->owner = 0;
      WakeAllConditionVariable(&gate->cv);
    }
  }
  ReleaseSRWLockExclusive(&gate->lock);
}

#else

typedef struct MucGate {
  pthread_mutex_t lock;
  pthread_cond_t cv;
  uint64_t owner;
  uint32_t depth;
} MucGate;

static int gate_init(MucGate* gate) {
  if (pthread_mutex_init(&gate->lock, NULL) != 0) return 0;
  if (pthread_cond_init(&gate->cv, NULL) != 0) {
    pthread_mutex_destroy(&gate->lock);
    return 0;
  }
  gate->owner = 0;
  gate->depth = 0;
  return 1;
}

static void gate_destroy(MucGate* gate) {
  pthread_cond_destroy(&gate->cv);
  pthread_mutex_destroy(&gate->lock);
  free(gate);
}

static void gate_lock(MucGate* gate, uint64_t owner) {
  pthread_mutex_lock(&gate->lock);
  while (gate->owner != 0 && gate->owner != owner) {
    pthread_cond_wait(&gate->cv, &gate->lock);
  }
  if (gate->owner == owner) {
    ++gate->depth;
  } else {
    gate->owner = owner;
    gate->depth = 1;
  }
  pthread_mutex_unlock(&gate->lock);
#ifdef MUC_TASK_DEBUG
  ++gate_lock_depth;
#endif
}

static void gate_unlock(MucGate* gate, uint64_t owner) {
#ifdef MUC_TASK_DEBUG
  if (gate_lock_depth > 0) --gate_lock_depth;
#endif
  pthread_mutex_lock(&gate->lock);
  if (gate->owner == owner && gate->depth != 0) {
    --gate->depth;
    if (gate->depth == 0) {
      gate->owner = 0;
      pthread_cond_broadcast(&gate->cv);
    }
  }
  pthread_mutex_unlock(&gate->lock);
}

#endif

uint64_t muc_rt_task_current_id(void) {
#ifdef MUC_TASK_RUNTIME
  gate_ensure_task_runtime();
  return muc_task_current_id();
#else
  return platform_thread_id();
#endif
}

void* muc_rt_gate_acquire(void** slot) {
  if (slot == NULL) return NULL;
  const uint64_t owner = muc_rt_task_current_id();
  if (owner == 0) {
    // 16 S16.6.R03.4: unattached external threads have no execution context and must not
    // enter shared-class locks; owner 0 is reserved for the unlocked gate state.
    fprintf(stderr, "muc: shared class lock called outside a task context\n");
    fflush(stderr);
    abort();
  }
  MucGate* gate = (MucGate*)gate_load_slot(slot);
  if (gate == NULL) {
    MucGate* fresh = (MucGate*)malloc(sizeof(MucGate));
    if (fresh == NULL) return NULL;
    if (!gate_init(fresh)) {
      free(fresh);
      return NULL;
    }
    if (!gate_store_if_empty(slot, fresh)) {
      gate_destroy(fresh);
      gate = (MucGate*)gate_load_slot(slot);
    } else {
      gate = fresh;
    }
  }
  gate_lock(gate, owner);
  return gate;
}

void muc_rt_gate_release(void* gate) {
  if (gate == NULL) return;
  const uint64_t owner = muc_rt_task_current_id();
  if (owner == 0) {
    fprintf(stderr, "muc: shared class lock called outside a task context\n");
    fflush(stderr);
    abort();
  }
  gate_unlock((MucGate*)gate, owner);
}

void muc_rt_gate_destroy(void* gate) {
  if (gate == NULL) return;
  gate_destroy((MucGate*)gate);
}
