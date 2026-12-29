// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      aarch64 (AAPCS64) context switch and root context initialization
// not:       task lifecycle, scheduler, or stack allocation
// pass:      runtime
// concept:   context switch assembly

#if defined(__APPLE__)
#define MUC_CTX_SYM(name) _##name
#define MUC_CTX_GLOBAL(name) .globl _##name
#else
#define MUC_CTX_SYM(name) name
#define MUC_CTX_GLOBAL(name) .globl name
#endif

.text

// Saved frame (176 bytes, SP 16-byte aligned):
//   0..80   x19-x28 (five stp pairs)
//   80..96  x29, x30
//   96..160 d8-d15 (four stp pairs)
//   160     fpcr
//   168     fpsr
// `sp` in MucContext points at offset 0 of this frame; the initial frame built by
// muc_ctx_prepare puts the task entry in the x30 slot.
//
// void muc_ctx_switch(MucContext* from (x0), MucContext* to (x1))
MUC_CTX_GLOBAL(muc_ctx_switch)
MUC_CTX_SYM(muc_ctx_switch):
  sub sp, sp, #176
  stp x19, x20, [sp, #0]
  stp x21, x22, [sp, #16]
  stp x23, x24, [sp, #32]
  stp x25, x26, [sp, #48]
  stp x27, x28, [sp, #64]
  stp x29, x30, [sp, #80]
  stp d8, d9, [sp, #96]
  stp d10, d11, [sp, #112]
  stp d12, d13, [sp, #128]
  stp d14, d15, [sp, #144]
  mrs x2, fpcr
  mrs x3, fpsr
  stp x2, x3, [sp, #160]

  mov x2, sp
  str x2, [x0]
  ldr x2, [x1]
  mov sp, x2

  ldp x2, x3, [sp, #160]
  msr fpcr, x2
  msr fpsr, x3
  ldp x19, x20, [sp, #0]
  ldp x21, x22, [sp, #16]
  ldp x23, x24, [sp, #32]
  ldp x25, x26, [sp, #48]
  ldp x27, x28, [sp, #64]
  ldp x29, x30, [sp, #80]
  ldp d8, d9, [sp, #96]
  ldp d10, d11, [sp, #112]
  ldp d12, d13, [sp, #128]
  ldp d14, d15, [sp, #144]
  add sp, sp, #176
  ret

// void muc_ctx_root_init(MucContext* context (x0))
MUC_CTX_GLOBAL(muc_ctx_root_init)
MUC_CTX_SYM(muc_ctx_root_init):
  stp xzr, xzr, [x0]
  stp xzr, xzr, [x0, #16]
  ret

#if !defined(__APPLE__)
.type muc_ctx_switch, %function
.size muc_ctx_switch, .-muc_ctx_switch
.type muc_ctx_root_init, %function
.size muc_ctx_root_init, .-muc_ctx_root_init
.section .note.GNU-stack,"",@progbits
#endif
