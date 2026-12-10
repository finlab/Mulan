// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the Mulan exception runtime ABI (exception object, descriptors, entry points)
// not:       code generation or platform unwinder internals
// pass:      runtime
// concept:   exception runtime

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define MUC_NORETURN [[noreturn]]
#else
#define MUC_NORETURN _Noreturn
#endif

// Bumped when the descriptor/exception ABI changes; the compiler embeds the runtime source
// together with this version so a stale cached runtime object is never linked.
#define MUC_RUNTIME_VERSION 1u
#define MUC_TYPE_DESCRIPTOR_MAGIC 0x4d554c414e544431ull  // "MULANTD1"
#define MUC_EXCEPTION_CLASS 0x4d554c414e000001ull        // "MULAN\1"

enum {
  // The descriptor names a class that may cross muc_rt_throw.
  MUC_TYPE_THROWABLE = 1u << 0,
  // The descriptor is one of the two roots; concrete errors keep the root bit too.
  MUC_TYPE_ERROR = 1u << 1,
  MUC_TYPE_EXCEPTION = 1u << 2,
  MUC_TYPE_INTERFACE = 1u << 3,
};

// One descriptor per class/interface name. `interfaces` is the transitive conformance
// closure, so an interface catch is a pointer walk; a class catch is pointer equality.
typedef struct muc_type_descriptor {
  uint64_t magic;
  const char* name;
  uint32_t flags;
  uint32_t interface_count;
  const struct muc_type_descriptor* const* interfaces;
} muc_type_descriptor;

typedef struct muc_lsda_action {
  uintptr_t landing_pad;
  uint32_t action;  // 0 = cleanup, non-zero = catch (catch-all dispatch happens in code)
} muc_lsda_action;

// Ownership: the caller transfers one reference of `payload` to the exception object.
// The runtime releases it from muc_rt_end_catch or the unwinder cleanup.
void muc_rt_throw(const muc_type_descriptor* type, void* payload);
MUC_NORETURN void muc_rt_rethrow(void* exception);
void* muc_rt_begin_catch(void* exception);
void muc_rt_end_catch(void* exception);
int muc_rt_exception_matches(void* exception, const muc_type_descriptor* type);
MUC_NORETURN void muc_rt_terminate(void);
uint32_t muc_rt_version(void);

// Internal helpers shared with the personality and unit tests.
int muc_rt_type_matches(const muc_type_descriptor* actual,
                        const muc_type_descriptor* target);
int muc_rt_lsda_lookup(const unsigned char* lsda, uintptr_t ip, uintptr_t region,
                       muc_lsda_action* out);

// The Itanium personality emitted into every function that can unwind. The Windows SEH
// shim (muc_eh_seh.c) calls this same routine through the SEH handler ABI.
int muc_personality(int version, int actions, uint64_t exception_class,
                    void* exception, void* context);

#ifdef __cplusplus
}
#endif
