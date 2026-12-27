// Secondary core entry. Runs from a private copy of the driver image, so every
// reference is PC relative. SPDX-License-Identifier: BSD-2-Clause-Patent
#include <AsmMacroLib.h>

// AresPumpEntry (x0 = PSCI context_id), MMU and caches off.
ASM_FUNC (AresPumpEntry)
  msr   daifset, #15
  mov   x19, x0
  adr   x20, ASM_PFX(AresPumpArgs)
  ldp   x1, x2, [x20]          // TTBR0, TCR
  ldp   x3, x4, [x20, #16]     // MAIR, SCTLR
  ldp   x5, x6, [x20, #32]     // Stack top, CurrentEL of the boot core
  adr   x7, PumpVectors
  mrs   x8, CurrentEL
  cmp   x8, x6
  b.ne  .                      // Tables are for another EL: never beats.
  ic    iallu
  dsb   nsh
  cmp   x8, #8
  b.eq  2f
  mov   x9, #(3 << 20)
  msr   cpacr_el1, x9
  msr   vbar_el1, x7
  msr   mair_el1, x3
  msr   tcr_el1, x2
  msr   ttbr0_el1, x1
  isb
  tlbi  vmalle1
  dsb   nsh
  isb
  msr   sctlr_el1, x4
  b     3f
2:
  mov   x9, #0x80000000
  msr   hcr_el2, x9
  mov   x9, #0x33ff
  msr   cptr_el2, x9
  msr   vbar_el2, x7
  msr   mair_el2, x3
  msr   tcr_el2, x2
  msr   ttbr0_el2, x1
  isb
  tlbi  alle2
  dsb   nsh
  isb
  msr   sctlr_el2, x4
3:
  isb
  mov   sp, x5
  mov   x29, xzr
  mov   x0, x19
  mov   x1, x20
  bl    ASM_PFX(AresPumpMain)
  b     .

// Record ESR and stop. The boot core notices the missing beats.
PumpFault:
  mrs   x1, CurrentEL
  cmp   x1, #8
  b.eq  1f
  mrs   x0, esr_el1
  b     2f
1:
  mrs   x0, esr_el2
2:
  movz  x1, #0x400e, lsl #16
  movk  x1, #0x0348            // PANEL_SHARED.PumpFault
  str   w0, [x1]
  dsb   sy
  b     .

  .balign 2048
PumpVectors:
  .rept 16
  .balign 128
  b     PumpFault
  .endr

  .balign 64
  .globl ASM_PFX(AresPumpArgs)
ASM_PFX(AresPumpArgs):
  .space 128
