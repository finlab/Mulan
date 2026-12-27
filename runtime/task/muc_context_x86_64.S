// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      x86_64 context switch (Windows x64 and System V) and root TEB capture
// not:       task lifecycle, scheduler, or stack allocation
// pass:      runtime
// concept:   context switch assembly

#if defined(_WIN32)

.text

// void muc_ctx_switch(MucContext* from (rcx), MucContext* to (rdx))
.globl muc_ctx_switch
muc_ctx_switch:
  pushq %rbp
  pushq %rbx
  pushq %rdi
  pushq %rsi
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  subq $176, %rsp
  movdqu %xmm6, 0(%rsp)
  movdqu %xmm7, 16(%rsp)
  movdqu %xmm8, 32(%rsp)
  movdqu %xmm9, 48(%rsp)
  movdqu %xmm10, 64(%rsp)
  movdqu %xmm11, 80(%rsp)
  movdqu %xmm12, 96(%rsp)
  movdqu %xmm13, 112(%rsp)
  movdqu %xmm14, 128(%rsp)
  movdqu %xmm15, 144(%rsp)
  stmxcsr 160(%rsp)
  fnstcw 164(%rsp)

  movq %rsp, 0(%rcx)
  // Keep the outgoing context's TEB stack snapshot current: the main root task shares the
  // main OS stack, which grows on demand, so the StackLimit captured at init goes stale
  // once the stack deepens. Stale limits make RtlUnwindEx reject valid frames with
  // STATUS_BAD_STACK after a park/resume cycle.
  movq %gs:8, %rax
  movq %rax, 8(%rcx)
  movq %gs:16, %rax
  movq %rax, 16(%rcx)
  movq %gs:0x1478, %rax
  movq %rax, 24(%rcx)
  movq 8(%rdx), %rax
  movq %rax, %gs:8
  movq 16(%rdx), %rax
  movq %rax, %gs:16
  movq 24(%rdx), %rax
  movq %rax, %gs:0x1478
  movq 0(%rdx), %rsp

  movdqu 0(%rsp), %xmm6
  movdqu 16(%rsp), %xmm7
  movdqu 32(%rsp), %xmm8
  movdqu 48(%rsp), %xmm9
  movdqu 64(%rsp), %xmm10
  movdqu 80(%rsp), %xmm11
  movdqu 96(%rsp), %xmm12
  movdqu 112(%rsp), %xmm13
  movdqu 128(%rsp), %xmm14
  movdqu 144(%rsp), %xmm15
  ldmxcsr 160(%rsp)
  fldcw 164(%rsp)
  addq $176, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rsi
  popq %rdi
  popq %rbx
  popq %rbp
  retq

// void muc_ctx_root_init(MucContext* context (rcx))
.globl muc_ctx_root_init
muc_ctx_root_init:
  movq $0, 0(%rcx)
  movq %gs:8, %rax
  movq %rax, 8(%rcx)
  movq %gs:16, %rax
  movq %rax, 16(%rcx)
  movq %gs:0x1478, %rax
  movq %rax, 24(%rcx)
  retq

#else

.text

// void muc_ctx_switch(MucContext* from (rdi), MucContext* to (rsi))
.globl muc_ctx_switch
.type muc_ctx_switch, @function
muc_ctx_switch:
  pushq %rbp
  pushq %rbx
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  subq $16, %rsp
  stmxcsr 0(%rsp)
  fnstcw 4(%rsp)

  movq %rsp, 0(%rdi)
  movq 0(%rsi), %rsp

  ldmxcsr 0(%rsp)
  fldcw 4(%rsp)
  addq $16, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rbx
  popq %rbp
  retq
.size muc_ctx_switch, .-muc_ctx_switch

// void muc_ctx_root_init(MucContext* context (rdi))
.globl muc_ctx_root_init
.type muc_ctx_root_init, @function
muc_ctx_root_init:
  movq $0, 0(%rdi)
  movq $0, 8(%rdi)
  movq $0, 16(%rdi)
  movq $0, 24(%rdi)
  retq
.size muc_ctx_root_init, .-muc_ctx_root_init

.section .note.GNU-stack,"",@progbits

#endif
