#ifndef MUC_GATE_H
#define MUC_GATE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Lazily allocate and acquire the per-object gate. Returns NULL on allocation failure. */
void* muc_rt_gate_acquire(void** slot);

/* Release one recursion level. `gate` may be NULL. */
void muc_rt_gate_release(void* gate);

/* Destroy a gate after the last strong reference is gone. No waiters may remain. */
void muc_rt_gate_destroy(void* gate);

/* Current execution identity: task id when the task runtime is linked, otherwise thread id. */
uint64_t muc_rt_task_current_id(void);

#ifdef __cplusplus
}
#endif

#endif
