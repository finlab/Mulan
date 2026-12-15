// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      platform context-switch structure and low-level entry points
// not:       task scheduler (muc_task.c) or public API
// pass:      runtime
// concept:   task context switching

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Fields [0..24] are read by the context-switch assembly (see muc_context_x86_64.S).
// Keep `sp`, `stack_base`, `stack_limit`, `deallocation` first and pointer-sized.
typedef struct MucContext {
  void* sp;
  void* stack_base;     // high end of the task's stack region (Windows TEB StackBase)
  void* stack_limit;    // low end of the task's usable stack (Windows TEB StackLimit)
  void* deallocation;   // reservation base (Windows TEB DeallocationStack)
} MucContext;

// Saves the current context into `from`, restores `to`, and updates platform stack limits
// when required by the ABI/OS (Windows x64 TEB). Called only from runtime C code.
void muc_ctx_switch(MucContext* from, MucContext* to);

// Captures the calling carrier's current OS stack limits into a root context.
void muc_ctx_root_init(MucContext* context);

// Builds an initial frame that resumes at `entry` when switched to. `stack_top` must be
// 16-byte aligned; the function-entry stack conventions (return slot, shadow space) are
// established here.
void muc_ctx_prepare(MucContext* context, void* stack_top, void* stack_base,
                     void* stack_limit, void* deallocation, void (*entry)(void));

#ifdef __cplusplus
}
#endif
