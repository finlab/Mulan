// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// Standalone runtime benchmark (not part of CTest).
// Build (Windows): cc -O2 -I runtime/task bench/task_runtime_bench.c
//   runtime/task/muc_task.c runtime/task/muc_context_x86_64.S -lpsapi -o task_bench.exe
// Build (other):   cc -O2 -I runtime/task bench/task_runtime_bench.c
//   runtime/task/muc_task.c runtime/task/muc_context_x86_64.S -o task_bench
// Run: ./task_bench [tasks] [carriers] [stack_bytes]

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "muc_task.h"
#include "muc_task_sync.h"

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
static double now_ms(void) {
  static LARGE_INTEGER frequency;
  if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
  LARGE_INTEGER counter;
  QueryPerformanceCounter(&counter);
  return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
}
static size_t committed_kb(void) {
  PROCESS_MEMORY_COUNTERS_EX counters;
  memset(&counters, 0, sizeof(counters));
  if (!GetProcessMemoryInfo(GetCurrentProcess(),
                            (PROCESS_MEMORY_COUNTERS*)&counters,
                            sizeof(counters))) {
    return 0;
  }
  return (size_t)(counters.PrivateUsage / 1024u);
}
#else
#include <time.h>
static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}
static size_t committed_kb(void) { return 0; }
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
  const size_t commit_before = committed_kb();

  const double start = now_ms();
  for (size_t i = 0; i < tasks; ++i) {
    if (muc_task_spawn(parked_task, NULL, stack_bytes, &handles[i]) != MUC_TASK_OK) {
      fprintf(stderr, "spawn failed at %zu\n", i);
      return 3;
    }
  }
  const double spawned = now_ms();
  const size_t commit_spawned = committed_kb();
  for (size_t i = 0; i < tasks; ++i) muc_task_semaphore_release(&gate);
  const double released = now_ms();
  for (size_t i = 0; i < tasks; ++i) {
    if (muc_task_join(handles[i], NULL) != MUC_TASK_OK) {
      fprintf(stderr, "join failed at %zu\n", i);
      return 4;
    }
  }
  const double finished = now_ms();
  const size_t commit_finished = committed_kb();
  free(handles);
  muc_task_runtime_shutdown();
  const double commit_delta = commit_spawned >= commit_before
                                  ? (double)(commit_spawned - commit_before)
                                  : 0.0;
  printf("tasks=%zu carriers=%zu stack=%zu spawn=%.1fms release=%.1fms join=%.1fms total=%.1fms "
         "commit_before_kb=%zu commit_spawned_kb=%zu commit_finished_kb=%zu "
         "commit_per_task_kb=%.2f\n",
         tasks, carriers, stack_bytes, spawned - start, released - spawned,
         finished - released, finished - start, commit_before, commit_spawned,
         commit_finished, tasks == 0 ? 0.0 : commit_delta / (double)tasks);
  return 0;
}
