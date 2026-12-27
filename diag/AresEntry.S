// AArch64 Linux Image entry for ares. Keep all early stack/data inside the FD.
// Copyright (c) 2011-2013, ARM Limited. All rights reserved.
// Copyright (c) 2015-2016, Linaro Limited. All rights reserved.
// SPDX-License-Identifier: BSD-2-Clause-Patent

#include <AsmMacroLib.h>
#include "../AresDiag.h"

ASM_FUNC(_ModuleEntryPoint)
  mov   x28, x0                     // original x0 (FDT)
  mov   x27, x1                     // image base, from adr x1, . at FD+0
  cbz   x27, _NeverReturn
  tst   x27, #0xfff
  b.ne  _NeverReturn
  ldr   w8, [x27, #0x38]
  ldr   w9, =0x644d5241
  cmp   w8, w9
  b.ne  _NeverReturn
  ldr   x8, [x27, #0x10]
  cmp   x8, #ARES_FD_LENGTH
  b.ne  _NeverReturn
  mrs   x10, CurrentEL
  cmp   x10, #4
  b.eq  0f
  cmp   x10, #8
  b.ne  _NeverReturn
0:
  mrs   x11, daif
  msr   daifset, #0xf
  add   x26, x27, #ARES_TRACE_OFFSET
  mov   x8, x26
  add   x9, x8, #0x1000
1:
  stp   xzr, xzr, [x8], #16
  cmp   x8, x9
  b.lo  1b
  ldr   x8, =ARES_TRACE_MAGIC
  mov   x9, #ARES_TRACE_BYTES
  stp   x8, x9, [x26]
  stp   x27, x28, [x26, #0x10]
  lsr   x10, x10, #2
  mov   x9, #ST_ENTRY
  stp   x10, x9, [x26, #0x20]
  str   x11, [x26, #0xa0]

  // No stack, relocated global, or callee-saved register is needed on fault.
  adr   x8, .LTracePointer
  str   x26, [x8]
  adr   x8, .LAresVectors
  tst   x8, #0x7ff
  b.ne  .LBadVector
  cmp   x10, #2
  b.eq  2f
  mrs   x9, sctlr_el1
  mrs   x11, vbar_el1
  msr   vbar_el1, x8
  b     3f
2:
  mrs   x9, sctlr_el2
  mrs   x11, vbar_el2
  msr   vbar_el2, x8
3:
  isb
  stp   x9, x11, [x26, #0x90]
  cbz   x28, .LBadPointer
  tst   x28, #7
  b.ne  .LBadPointer

#if (FixedPcdGet32 (PcdVFPEnabled))
  bl    ArmEnableVFP
#endif

  mov   x9, #ST_RELOCATING
  str   x9, [x26, #0x28]
  // Never let the QEMU debug library look up a PL011 through its default FDT.
  adr   x8, PcdGet64 (PcdDeviceTreeInitialBaseAddress)
  str   xzr, [x8]
  adr   x8, PcdGet64 (PcdFdBaseAddress)
  adr   x9, PcdGet64 (PcdFvBaseAddress)
  add   x7, x27, #ARES_FV_OFFSET
  str   x27, [x8]
  str   x7, [x9]
  mov   sp, x7
  mov   x29, xzr                   // frame chain must never reach LK
  mov   x0, x7
  adr   x1, PeCoffLoaderImageReadFromMemory
  bl    RelocatePeCoffImage
  cbz   w0, .LBadRelocation

  mov   x0, x27
  mov   x1, x28
  adr   x2, PcdGet64 (PcdSystemMemoryBase)
  adr   x3, PcdGet64 (PcdSystemMemorySize)
  bl    AresDispatch
  cbz   w0, _NeverReturn

  // Only an explicitly identified QEMU virt machine may select the high stack.
  adr   x8, PcdGet64 (PcdDeviceTreeInitialBaseAddress)
  add   x9, x27, #64
  str   x9, [x8]
  ldr   x8, [x26, #0x98]
  mrs   x9, CurrentEL
  cmp   x9, #8
  b.eq  4f
  msr   vbar_el1, x8
  b     5f
4:
  msr   vbar_el2, x8
5:
  isb
  ldr   x8, [x26, #0xa0]
  msr   daif, x8
  b     .LVirtContinue

.LBadPointer:
  mov   x8, #WHY_POINTER
  b     .LReject
.LBadVector:
  mov   x8, #WHY_VECTOR
  b     .LReject
.LBadRelocation:
  mov   x8, #WHY_RELOCATION
.LReject:
  str   x8, [x26, #0x30]
_NeverReturn:
  dsb   sy
  wfe
  b     _NeverReturn

  .balign 8
.LTracePointer:
  .quad 0
  .ltorg

  .macro ARES_VECTOR index
  // Terminal vectors only: use TPIDR_EL0 as a scratch save for IP0.
  msr   tpidr_el0, x16
  ldr   x16, .LTracePointer
  ldr   x16, [x16, #0xe0]
  cbnz  x16, _NeverReturn          // preserve first fault if drawing faults
  ldr   x16, .LTracePointer
  str   x15, [x16, #0x178]
  mov   x15, #\index
  b     .LException
  .space 96
  .endm

  .balign 2048
.LAresVectors:
  .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
  ARES_VECTOR \n
  .endr
.LException:
  msr   daifset, #0xf
  str   x15, [x16, #0xa8]
  stp   x0, x1, [x16, #0x100]
  stp   x2, x3, [x16, #0x110]
  stp   x4, x5, [x16, #0x120]
  stp   x6, x7, [x16, #0x130]
  stp   x8, x9, [x16, #0x140]
  stp   x10, x11, [x16, #0x150]
  stp   x12, x13, [x16, #0x160]
  str   x14, [x16, #0x170]
  mrs   x9, tpidr_el0
  stp   x9, x17, [x16, #0x180]
  stp   x18, x19, [x16, #0x190]
  stp   x20, x21, [x16, #0x1a0]
  stp   x22, x23, [x16, #0x1b0]
  stp   x24, x25, [x16, #0x1c0]
  stp   x26, x27, [x16, #0x1d0]
  stp   x28, x29, [x16, #0x1e0]
  str   x30, [x16, #0x1f0]
  mrs   x17, CurrentEL
  cmp   x17, #8
  b.eq  6f
  mrs   x10, esr_el1
  mrs   x11, elr_el1
  mrs   x12, far_el1
  mrs   x13, spsr_el1
  b     7f
6:
  mrs   x10, esr_el2
  mrs   x11, elr_el2
  mrs   x12, far_el2
  mrs   x13, spsr_el2
7:
  stp   x10, x11, [x16, #0xb0]
  stp   x12, x13, [x16, #0xc0]
  mov   x14, sp
  cmp   x15, #4
  b.hs  8f
  mrs   x14, sp_el0
8:
  stp   x14, x30, [x16, #0xd0]
  ldr   x10, =ARES_TRAP_MAGIC
  dsb   sy
  str   x10, [x16, #0xe0]
  dsb   sy
  ldr   x9, [x16, #ARES_ARMED]
  cmp   x9, #1
  b.ne  _NeverReturn              // no C before relocation and board checks
  add   x9, x16, #(ARES_IRQ_STACK_TOP - ARES_TRACE_OFFSET)
  mov   sp, x9
  mov   x29, xzr
  mov   x0, x16
  bl    AresScreenShow
  b     _NeverReturn
  .ltorg

.LVirtContinue:
  // The build overlay appends the unmodified upstream QEMU stack selection.
