/** @file  GICv3 state inherited from LK: snapshot and cleanup.
    EDK II assumes a clean CPU interface; Linux programs these itself.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_GIC_H_
#define ARES_GIC_H_

#define ARES_MRS(Reg)  ({ UINT64 V_; __asm__ volatile ("mrs %0, " Reg : "=r" (V_)); V_; })
#define ARES_MSR(Reg, Val) \
  do { UINT64 V_ = (Val); __asm__ volatile ("msr " Reg ", %0\n isb" :: "r" (V_)); } while (0)
#define ICC_CTLR   "S3_0_C12_C12_4"
#define ICC_AP1R0  "S3_0_C12_C9_0"
#define ICC_RPR    "S3_0_C12_C11_3"
#define ICC_HPPIR1 "S3_0_C12_C12_2"
#define ICC_PMR    "S3_0_C4_C6_0"
#define ICC_GRPEN1 "S3_0_C12_C12_7"
#define ARES_REG(Base, Off)  (*(volatile UINT32 *)(UINTN)((Base) + (Off)))
#define ARES_SGI       0x10000U       // SGI/PPI frame
#define ARES_TIMERS    0x6c000000U    // PPI 26, 27, 29, 30

// This CPU's redistributor, 0 if absent. ares lists one 2 MiB region.
STATIC inline UINT64
AresGicr (UINT64 Base)
{
  UINT64 Mpidr = ARES_MRS ("mpidr_el1");
  UINT32 Aff = (UINT32)(Mpidr & 0xffffff) | (UINT32)((Mpidr >> 32) & 0xff) << 24;
  UINT32 Index, Typer;
  for (Index = 0; Index < 16; Index++) {
    Typer = ARES_REG (Base, 8);
    if (ARES_REG (Base, 12) == Aff) { return Base; }
    if (Typer & BIT4) { break; }
    Base += (Typer & BIT1) ? 0x40000 : 0x20000;
  }
  return 0;
}

STATIC inline VOID
AresGicReport (CONST CHAR8 *When, UINT64 Dist, UINT64 R)
{
  DEBUG ((DEBUG_ERROR, "GIC %a: EL%d MPIDR %Lx GICD %x GICR %Lx\n", When,
    (UINT32)(ARES_MRS ("CurrentEL") >> 2) & 3, ARES_MRS ("mpidr_el1"), ARES_REG (Dist, 0), R));
  DEBUG ((DEBUG_ERROR, " CTLR %Lx PMR %Lx GRPEN1 %Lx RPR %Lx AP1R0 %Lx HPPIR1 %Lx\n",
    ARES_MRS (ICC_CTLR), ARES_MRS (ICC_PMR), ARES_MRS (ICC_GRPEN1), ARES_MRS (ICC_RPR),
    ARES_MRS (ICC_AP1R0), ARES_MRS (ICC_HPPIR1)));
  if (R == 0) { return; }
  DEBUG ((DEBUG_ERROR, " WAKER %x GROUP %x ENABLE %x PEND %x ACTIVE %x PRI27 %x\n",
    ARES_REG (R, 0x14), ARES_REG (R, ARES_SGI + 0x80), ARES_REG (R, ARES_SGI + 0x100),
    ARES_REG (R, ARES_SGI + 0x200), ARES_REG (R, ARES_SGI + 0x300),
    ARES_REG (R, ARES_SGI + 0x418) >> 24));
}

STATIC inline VOID
AresGicPrepare (UINT64 Dist, UINT64 Redist)
{
  UINT64 R = AresGicr (Redist);
#ifdef ARES_SHELL_SIM
  // Leave the state under suspicion, so QEMU exercises the cleanup.
  ARES_MSR (ICC_CTLR, ARES_MRS (ICC_CTLR) | BIT1);
  if (R != 0) { ARES_REG (R, ARES_SGI + 0x300) = BIT27; }
#endif
  AresGicReport ("inherited", Dist, R);
#ifndef ARES_GIC_NOFIX
  if (R != 0) {
    UINT32 Wait;
    // WAKER is ignored from non-secure state if the GIC has two security states.
    ARES_REG (R, 0x14) &= ~(UINT32)BIT1;
    for (Wait = 1000000; Wait && (ARES_REG (R, 0x14) & BIT2); Wait--) { }
    ARES_REG (R, ARES_SGI + 0x180) = ARES_TIMERS;   // Disable, TimerDxe enables again.
    for (Wait = 1000000; Wait && (ARES_REG (R, 0) & BIT3); Wait--) { }
    ARES_REG (R, ARES_SGI + 0x380) = ARES_TIMERS;   // Drop stale active state.
  }
  ARES_MSR (ICC_AP1R0, 0);                          // Drop stale running priority.
  ARES_MSR (ICC_CTLR, ARES_MRS (ICC_CTLR) & ~(UINT64)BIT1);  // EOI also deactivates.
#endif
}
#endif
