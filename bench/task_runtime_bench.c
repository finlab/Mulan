// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// Standalone runtime benchmark (not part of CTest).
// Build:
//   cc -O2 -I runtime/task bench/task_runtime_bench.c
//      runtime/task/muc_task.c runtime/task/muc_context_x86_64.S -o task_bench
// Run: ./task_bench [tasks] [carriers] [stack_bytes]

#include <stdio.h>
#include <stdlib.h>

#include "muc_task.h"
#include "muc_task_sync.h"

#if defined(_WIN32)
#include <windows.h>
static double now_ms(void) {
  static LARGE_INTEGER frequency;
  if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
  LARGE_INTEGER counter;
  QueryPerformanceCounter(&counter);
  return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
}
#else
#include <time.h>
static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}
#endif

static MucTaskSemaphore gate;

static void parked_task(void* argument) {
  (void)argument;
  muc_task_semaphore_acquire(&gate);
}

int main(int argc, char** argv) {
  const size_t tasks = argc > 1 ? (size_t)strtoull(argv[1], NULL, 10) : 100000;
  const size_t carriers = argc > 2 ? (size_t)strtoull(argv[2], NULL, 10) : 4;
  const size_t stack_bytes = argc > 3 ? (size_t)strtoull(argv[3], NULL, 10) : 16384;
  const MucTaskConfig config = {carriers, stack_bytes};
  if (muc_task_runtime_init_config(&config) != MUC_TASK_OK) {
    fprintf(stderr, "runtime init failed\n");
    return 1;
  }
  muc_task_semaphore_init(&gate, 0);
  MucTask** handles = (MucTask**)calloc(tasks, sizeof(MucTask*));
  if (handles == NULL) return 2;

  const double start = now_ms();
  for (size_t i = 0; i < tasks; ++i) {
    if (muc_task_spawn(parked_task, NULL, stack_bytes, &handles[i]) != MUC_TASK_OK) {
      fprintf(stderr, "spawn failed at %zu\n", i);
      return 3;
    }
  }
  const double spawned = now_ms();
  for (size_t i = 0; i < tasks; ++i) muc_task_semaphore_release(&gate);
  const double released = now_ms();
  for (size_t i = 0; i < tasks; ++i) {
    if (muc_task_join(handles[i], NULL) != MUC_TASK_OK) {
      fprintf(stderr, "join failed at %zu\n", i);
      return 4;
    }
  }
  const double finished = now_ms();
  free(handles);
  muc_task_runtime_shutdown();
  printf("tasks=%zu carriers=%zu stack=%zu spawn=%.1fms release=%.1fms join=%.1fms total=%.1fms\n",
         tasks, carriers, stack_bytes, spawned - start, released - spawned,
         finished - released, finished - start);
  return 0;
}
