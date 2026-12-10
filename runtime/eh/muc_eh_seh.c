// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the Windows SEH handler shim that drives muc_personality
// not:       the language personality itself (muc_eh.c)
// pass:      runtime
// concept:   exception runtime

#include "muc_eh.h"

#include <stdlib.h>
#include <unwind.h>
#include <windows.h>

#define STATUS_USER_DEFINED (1U << 29)
#define GCC_MAGIC (('G' << 16) | ('C' << 8) | 'C')
#define STATUS_GCC_THROW (STATUS_USER_DEFINED | (0U << 24) | GCC_MAGIC)
#define STATUS_GCC_UNWIND (STATUS_USER_DEFINED | (1U << 24) | GCC_MAGIC)

// Layout of libgcc's private SEH _Unwind_Context. The shim only passes it to libgcc's
// _Unwind_* entry points, which own the real definition; a libgcc upgrade must re-run the
// exception regression suite.
struct muc_unwind_context {
  uintptr_t cfa;
  uintptr_t ra;
  uintptr_t reg[2];
  PDISPATCHER_CONTEXT disp;
};

EXCEPTION_DISPOSITION muc_personality_seh0(PEXCEPTION_RECORD ms_exc, void* this_frame,
                                           PCONTEXT ms_orig_context,
                                           PDISPATCHER_CONTEXT ms_disp) {
  const DWORD flags = ms_exc->ExceptionFlags;
  const DWORD code = ms_exc->ExceptionCode;
  struct _Unwind_Exception* exception =
      (struct _Unwind_Exception*)ms_exc->ExceptionInformation[0];
  if (code != STATUS_GCC_THROW && code != STATUS_GCC_UNWIND) {
    return ExceptionContinueSearch;
  }
  struct muc_unwind_context context;
  context.cfa = ms_disp->ContextRecord->Rsp;
  context.ra = ms_disp->ControlPc;
  context.reg[0] = 0;
  context.reg[1] = 0;
  context.disp = ms_disp;
  struct _Unwind_Context* gcc_context = (struct _Unwind_Context*)&context;

  if (flags & EXCEPTION_TARGET_UNWIND) {
    // The unwinder installs TargetIp/TargetFrame; supply the landing-pad selector.
    ms_disp->ContextRecord->Rdx = ms_exc->ExceptionInformation[3];
    return ExceptionContinueSearch;
  }

  if (code == STATUS_GCC_UNWIND) {
    if (ms_exc->ExceptionInformation[1] == (ULONG_PTR)this_frame) {
      RtlUnwindEx(this_frame, (PVOID)ms_exc->ExceptionInformation[2], ms_exc,
                  (PVOID)exception, ms_orig_context, ms_disp->HistoryTable);
      abort();
    }
    return ExceptionContinueSearch;
  }

  if (exception == NULL) return ExceptionContinueSearch;

  if (flags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
    // Phase 2: run cleanups and install the catch pad chosen in phase 1.
    const int reason = muc_personality(1, _UA_CLEANUP_PHASE, exception->exception_class,
                                       exception, gcc_context);
    if (reason == _URC_CONTINUE_UNWIND) return ExceptionContinueSearch;
    if (reason != _URC_INSTALL_CONTEXT) abort();
    ms_exc->ExceptionInformation[1] = (ULONG_PTR)this_frame;
    ms_exc->ExceptionInformation[2] = (ULONG_PTR)context.ra;
    ms_exc->ExceptionInformation[3] = (ULONG_PTR)context.reg[1];
    RaiseException(STATUS_GCC_UNWIND, EXCEPTION_NONCONTINUABLE, 4,
                   ms_exc->ExceptionInformation);
    abort();
  }

  // Phase 1: search for a handler frame.
  const int reason = muc_personality(1, _UA_SEARCH_PHASE, exception->exception_class,
                                     exception, gcc_context);
  if (reason == _URC_CONTINUE_UNWIND) return ExceptionContinueSearch;
  if (reason != _URC_HANDLER_FOUND) abort();
  const int install = muc_personality(1, _UA_CLEANUP_PHASE | _UA_HANDLER_FRAME,
                                      exception->exception_class, exception, gcc_context);
  if (install != _URC_INSTALL_CONTEXT) abort();
  ms_exc->NumberParameters = 4;
  ms_exc->ExceptionInformation[1] = (ULONG_PTR)this_frame;
  ms_exc->ExceptionInformation[2] = (ULONG_PTR)context.ra;
  ms_exc->ExceptionInformation[3] = (ULONG_PTR)context.reg[1];
  RtlUnwindEx(this_frame, (PVOID)context.ra, ms_exc, (PVOID)context.reg[0],
              ms_orig_context, ms_disp->HistoryTable);
  abort();
}
