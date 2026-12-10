// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the table-driven exception runtime (throw/catch/personality/LSDA)
// not:       the Windows SEH handler ABI shim (muc_eh_seh.c)
// pass:      runtime
// concept:   exception runtime

#include "muc_eh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unwind.h>

#define MUC_EXCEPTION_MAGIC 0x4d554c414e455831ull  // "MULANEX1"

struct muc_exception {
  struct _Unwind_Exception unwind;  // must stay first: the unwinder hands this back
  const muc_type_descriptor* type;
  void* payload;
  uint64_t magic;
};

// The object references are module runtime hooks (muc_rt_retain/release), so the exception
// runtime owns one reference without knowing the RC layout.
extern void muc_rt_retain(void* pointer);
extern void muc_rt_release(void* pointer);

// Set while cleanup landing pads run. A throw from a destructor/cleanup path must not start a
// second unwind; it terminates instead.
static _Thread_local int muc_in_cleanup;

enum {
  DW_EH_PE_omit = 0xff,
  DW_EH_PE_absptr = 0x00,
  DW_EH_PE_uleb128 = 0x01,
  DW_EH_PE_udata2 = 0x02,
  DW_EH_PE_udata4 = 0x03,
  DW_EH_PE_udata8 = 0x04,
  DW_EH_PE_sleb128 = 0x09,
  DW_EH_PE_sdata2 = 0x0a,
  DW_EH_PE_sdata4 = 0x0b,
  DW_EH_PE_sdata8 = 0x0c,
  DW_EH_PE_pcrel = 0x10,
  DW_EH_PE_datarel = 0x30,
  DW_EH_PE_indirect = 0x80,
};

static uint64_t read_uleb(const uint8_t** cursor) {
  uint64_t value = 0;
  unsigned shift = 0;
  for (;;) {
    const uint8_t byte = *(*cursor)++;
    value |= (uint64_t)(byte & 0x7f) << shift;
    if ((byte & 0x80) == 0) break;
    shift += 7;
  }
  return value;
}

static int64_t read_sleb(const uint8_t** cursor) {
  int64_t value = 0;
  unsigned shift = 0;
  uint8_t byte = 0;
  do {
    byte = *(*cursor)++;
    value |= (int64_t)(byte & 0x7f) << shift;
    shift += 7;
  } while (byte & 0x80);
  if (shift < 64 && (byte & 0x40)) value |= -((int64_t)1 << shift);
  return value;
}

static uintptr_t read_encoded(const uint8_t** cursor, uint8_t encoding, uintptr_t datarel) {
  const uint8_t* field = *cursor;
  uintptr_t value = 0;
  switch (encoding & 0x0f) {
    case DW_EH_PE_absptr:
      memcpy(&value, *cursor, sizeof(value));
      *cursor += sizeof(value);
      break;
    case DW_EH_PE_uleb128:
      value = (uintptr_t)read_uleb(cursor);
      break;
    case DW_EH_PE_udata2: {
      uint16_t raw;
      memcpy(&raw, *cursor, sizeof(raw));
      *cursor += sizeof(raw);
      value = raw;
      break;
    }
    case DW_EH_PE_udata4: {
      uint32_t raw;
      memcpy(&raw, *cursor, sizeof(raw));
      *cursor += sizeof(raw);
      value = raw;
      break;
    }
    case DW_EH_PE_udata8: {
      uint64_t raw;
      memcpy(&raw, *cursor, sizeof(raw));
      *cursor += sizeof(raw);
      value = (uintptr_t)raw;
      break;
    }
    case DW_EH_PE_sleb128:
      value = (uintptr_t)read_sleb(cursor);
      break;
    case DW_EH_PE_sdata2: {
      int16_t raw;
      memcpy(&raw, *cursor, sizeof(raw));
      *cursor += sizeof(raw);
      value = (uintptr_t)(intptr_t)raw;
      break;
    }
    case DW_EH_PE_sdata4: {
      int32_t raw;
      memcpy(&raw, *cursor, sizeof(raw));
      *cursor += sizeof(raw);
      value = (uintptr_t)(intptr_t)raw;
      break;
    }
    case DW_EH_PE_sdata8: {
      int64_t raw;
      memcpy(&raw, *cursor, sizeof(raw));
      *cursor += sizeof(raw);
      value = (uintptr_t)raw;
      break;
    }
    default:
      // LLVM only emits the encodings above for MSVC/GNU exception tables.
      abort();
  }
  switch (encoding & 0x70) {
    case DW_EH_PE_pcrel: value += (uintptr_t)field; break;
    case DW_EH_PE_datarel: value += datarel; break;
    default: break;
  }
  if (encoding & DW_EH_PE_indirect) value = *(const uintptr_t*)value;
  return value;
}

int muc_rt_type_matches(const muc_type_descriptor* actual,
                        const muc_type_descriptor* target) {
  if (actual == NULL || target == NULL) return 0;
  if ((target->flags & MUC_TYPE_INTERFACE) == 0) return actual == target;
  if (actual == target) return 1;
  for (uint32_t index = 0; index < actual->interface_count; ++index) {
    if (actual->interfaces[index] == target) return 1;
  }
  return 0;
}

int muc_rt_lsda_lookup(const unsigned char* lsda, uintptr_t ip, uintptr_t region,
                       muc_lsda_action* out) {
  const uint8_t* cursor = lsda;
  const uint8_t lpstart_encoding = *cursor++;
  uintptr_t lpstart = region;
  if (lpstart_encoding != DW_EH_PE_omit) {
    lpstart = read_encoded(&cursor, lpstart_encoding, region);
  }
  const uint8_t ttype_encoding = *cursor++;
  if (ttype_encoding != DW_EH_PE_omit) (void)read_uleb(&cursor);  // type table unused
  const uint8_t call_site_encoding = *cursor++;
  const uint64_t call_site_length = read_uleb(&cursor);
  const uint8_t* end = cursor + call_site_length;
  while (cursor < end) {
    const uintptr_t start = read_encoded(&cursor, call_site_encoding, lpstart);
    const uintptr_t length = read_encoded(&cursor, call_site_encoding, lpstart);
    const uintptr_t landing_pad = read_encoded(&cursor, call_site_encoding, lpstart);
    const uint64_t action = read_uleb(&cursor);
    if (ip < lpstart + start || ip >= lpstart + start + length) continue;
    if (landing_pad == 0) return 0;
    out->landing_pad = lpstart + landing_pad;
    out->action = (uint32_t)action;
    return 1;
  }
  return 0;
}

static struct muc_exception* as_exception(void* pointer) {
  struct muc_exception* exception = (struct muc_exception*)pointer;
  if (exception == NULL || exception->magic != MUC_EXCEPTION_MAGIC) return NULL;
  return exception;
}

static void muc_exception_cleanup(_Unwind_Reason_Code reason,
                                  struct _Unwind_Exception* unwind) {
  (void)reason;
  struct muc_exception* exception = (struct muc_exception*)unwind;
  if (exception->magic != MUC_EXCEPTION_MAGIC) return;
  exception->magic = 0;
  if (exception->payload != NULL) muc_rt_release(exception->payload);
  free(exception);
}

MUC_NORETURN void muc_rt_terminate(void) {
  fflush(stdout);
  fflush(stderr);
  abort();
}

void muc_rt_throw(const muc_type_descriptor* type, void* payload) {
  if (muc_in_cleanup) muc_rt_terminate();
  // Phase 3/4 replace these with constructed NullReferenceError/TypeCastError objects.
  if (type == NULL || type->magic != MUC_TYPE_DESCRIPTOR_MAGIC ||
      (type->flags & MUC_TYPE_THROWABLE) == 0 || payload == NULL) {
    muc_rt_terminate();
  }
  struct muc_exception* exception = (struct muc_exception*)malloc(sizeof(*exception));
  if (exception == NULL) muc_rt_terminate();
  memset(exception, 0, sizeof(*exception));
  exception->unwind.exception_class = MUC_EXCEPTION_CLASS;
  exception->unwind.exception_cleanup = muc_exception_cleanup;
  exception->type = type;
  exception->payload = payload;
  exception->magic = MUC_EXCEPTION_MAGIC;
  _Unwind_Reason_Code code = _Unwind_RaiseException(&exception->unwind);
  (void)code;
  muc_in_cleanup = 0;
  printf("uncaught exception: %s\n", type->name != NULL ? type->name : "<unknown>");
  fflush(stdout);
  abort();
}

MUC_NORETURN void muc_rt_rethrow(void* pointer) {
  struct muc_exception* exception = as_exception(pointer);
  if (exception == NULL) muc_rt_terminate();
  _Unwind_Resume(&exception->unwind);
  abort();
}

void* muc_rt_begin_catch(void* pointer) {
  struct muc_exception* exception = as_exception(pointer);
  if (exception == NULL) muc_rt_terminate();
  if (exception->payload != NULL) muc_rt_retain(exception->payload);
  return exception->payload;
}

void muc_rt_end_catch(void* pointer) {
  struct muc_exception* exception = as_exception(pointer);
  if (exception == NULL) return;
  exception->magic = 0;
  if (exception->payload != NULL) muc_rt_release(exception->payload);
  free(exception);
}

int muc_rt_exception_matches(void* pointer, const muc_type_descriptor* type) {
  struct muc_exception* exception = as_exception(pointer);
  if (exception == NULL || type == NULL) return 0;
  return muc_rt_type_matches(exception->type, type);
}

uint32_t muc_rt_version(void) { return MUC_RUNTIME_VERSION; }

int muc_personality(int version, int actions, uint64_t exception_class, void* exception,
                    void* context_pointer) {
  (void)version;
  struct _Unwind_Context* context = (struct _Unwind_Context*)context_pointer;
  const int ours = exception_class == MUC_EXCEPTION_CLASS;
  if ((actions & _UA_SEARCH_PHASE) != 0 && !ours) return _URC_CONTINUE_UNWIND;
  const unsigned char* lsda =
      (const unsigned char*)_Unwind_GetLanguageSpecificData(context);
  if (lsda == NULL) return _URC_CONTINUE_UNWIND;
  int before_instruction = 0;
  uintptr_t ip = (uintptr_t)_Unwind_GetIPInfo(context, &before_instruction);
  if (!before_instruction) --ip;
  const uintptr_t region = (uintptr_t)_Unwind_GetRegionStart(context);
  muc_lsda_action hit;
  if (!muc_rt_lsda_lookup(lsda, ip, region, &hit)) return _URC_CONTINUE_UNWIND;

  if ((actions & _UA_SEARCH_PHASE) != 0) {
    if (ours && hit.action != 0) return _URC_HANDLER_FOUND;
    return _URC_CONTINUE_UNWIND;
  }
  if ((actions & _UA_CLEANUP_PHASE) != 0) {
    // A foreign exception only runs Mulan cleanups; it cannot be caught here.
    if (hit.action != 0 && !ours) return _URC_CONTINUE_UNWIND;
    // Catch-all dispatch: the first try pad is the handler frame, so any catch action is
    // installed in phase 2 even though the Itanium unwinder does not pass _UA_HANDLER_FRAME.
    muc_in_cleanup = hit.action == 0 ? 1 : 0;
    _Unwind_SetGR(context, 0, (uintptr_t)exception);
    _Unwind_SetGR(context, 1, (uintptr_t)hit.action);
    _Unwind_SetIP(context, (uintptr_t)hit.landing_pad);
    return _URC_INSTALL_CONTEXT;
  }
  return _URC_CONTINUE_UNWIND;
}
