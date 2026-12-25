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
#define MUC_RUNTIME_VERSION 6u
#define MUC_TYPE_DESCRIPTOR_MAGIC 0x4d554c414e544431ull  // "MULANTD1"
#define MUC_EXCEPTION_CLASS 0x4d554c414e000001ull        // "MULAN\1"

enum {
  // The descriptor names a class or interface that may cross muc_rt_throw.
  MUC_TYPE_THROWABLE = 1u << 0,
  // Bit 1 is retired (it was the removed Error exception root).
  MUC_TYPE_EXCEPTION = 1u << 2,
  MUC_TYPE_INTERFACE = 1u << 3,
};

// One descriptor per class/interface name. `interfaces` is the transitive conformance
// closure, so an interface catch is a pointer walk; a class catch is pointer equality.
// `tag` is the compiler's module-local type tag, used to build a dynamic interface value
// when an interface catch binds its exception (cross-module descriptors are a later phase).
typedef struct muc_type_descriptor {
  uint64_t magic;
  const char* name;
  uint32_t flags;
  uint32_t interface_count;
  const struct muc_type_descriptor* const* interfaces;
  uint64_t tag;
} muc_type_descriptor;

typedef struct muc_lsda_action {
  uintptr_t landing_pad;
  uint32_t action;  // 0 = cleanup, non-zero = catch (catch-all dispatch happens in code)
} muc_lsda_action;

// Ownership: the caller transfers one reference of `payload` to the exception object.
// The runtime releases it from muc_rt_end_catch or the unwinder cleanup.
void muc_rt_throw(const muc_type_descriptor* type, void* payload);
// Diagnostic variant: copies `message` (or uses `message_len < 0` as a C string).
void muc_rt_throw_msg(const muc_type_descriptor* type, void* payload,
                      const char* message, long long message_len);
// Allocation-failure variant: `payload` is the static OutOfMemoryException object and the
// exception record comes from a reserved pool, so raising never allocates (14 S14.3.R02.4).
void muc_rt_throw_oom(const muc_type_descriptor* type, void* payload);
MUC_NORETURN void muc_rt_rethrow(void* exception);
// Continue unwinding in the caller after this frame's cleanups ran.
MUC_NORETURN void muc_rt_resume(void* exception);
// The descriptor of the thrown object (null when `exception` is not a Mulan exception).
const muc_type_descriptor* muc_rt_exception_type(void* exception);
// Compiler-generated descriptor queries used by aggregate Error inspection. The returned
// name is a static NUL-terminated string; an unknown/null descriptor yields "" / 0.
const char* muc_rt_descriptor_name(const void* type_descriptor);
uint64_t muc_rt_descriptor_name_len(const void* type_descriptor);
// Releases the active exception record after a boundary handler reported it, so an
// exiting startup path does not leave the record allocated.
void muc_rt_unit_boundary_cleanup(void);
void* muc_rt_begin_catch(void* exception);
void muc_rt_end_catch(void* exception);
int muc_rt_exception_matches(void* exception, const muc_type_descriptor* type);
MUC_NORETURN void muc_rt_terminate(void);
// An exception reached a boundary that must not propagate (noexcept/export/destructor):
// report it like an uncaught exception, then abort.
MUC_NORETURN void muc_rt_uncaught(void);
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
