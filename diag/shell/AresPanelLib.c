/** @file  Reuses the LK command-mode pipe exactly like the proven SEC path.
    No PLL, PHY, DSC, route, power, panel or watchdog mode writes.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "AresPanel.h"

#define REG(A)  (*(volatile UINT32 *)(UINTN)(A))
#define SYNC()  __asm__ volatile ("dsb sy" ::: "memory")
#define SPM     0x10006000U
#define WDT     0x10007000U
#define KEYPAD  0x10010000U
#define OVL     0x14000000U
#define OVL2    0x14001000U
#define DSI     0x1400e000U
#define MMSYS   0x14116000U
#define MUTEX   0x14117000U
#define FB      0x77620000U
#define VRAM    0x027e0000U
#define RECT    ((PANEL_HEIGHT << 16) | PANEL_WIDTH)

#ifndef ARES_SHELL_SIM
STATIC UINT64
Counter (VOID)
{
  UINT64 V;
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (V) :: "memory");
  return V;
}

STATIC UINT64
Frequency (VOID)
{
  UINT64 V;
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V));
  return V != 0 ? V : 13000000;   // A secondary core may start without it.
}
#endif

VOID
PanelKickWatchdog (VOID)
{
  // Driven by the DXE timer, so a dead timer still ends in a hardware reset.
#ifndef ARES_SHELL_SIM
  REG (WDT + 8) = 0x1971;
  SYNC ();
#endif
}

UINT32
PanelPixel (CONST PANEL_SURFACE *S, UINT32 Rgb)
{
  Rgb &= 0xffffff;
  if (S->Format & BIT24) { Rgb = ((Rgb & 255) << 16) | (Rgb & 0xff00) | (Rgb >> 16); }
  return (S->Format & BIT12) ? (Rgb << 8) | 255 : Rgb | 0xff000000U;
}

#ifdef ARES_SHELL_SIM
BOOLEAN
PanelProbe (PANEL_SURFACE *S)
{
  S->Address = FB; S->Pitch = 1088; S->Format = 0x2000;
  return TRUE;
}

BOOLEAN
PanelFlush (VOID)
{
  PANEL_STATE->Frames++;
  return TRUE;
}

BOOLEAN
PanelKeys (UINT32 *Down)
{
  *Down = REG (0x79dff000) & 3;  // Poked by the QEMU test, outside the image.
  return TRUE;
}
#else
STATIC BOOLEAN
Layer (UINT32 Base, PANEL_SURFACE *S)
{
  UINT32 Src, I, Offset, Con, Address, Pitch;
  Src = REG (Base + 0x2c) & 15;
  if (!Src || (Src & (Src - 1)) || (Base == OVL2 && Src > 2) || (REG (Base + 0x324) & 7) ||
      !(REG (Base + 0xc) & 1) || REG (Base + 0x20) != RECT ||
      (REG (Base + 0x24) & (Src << 4))) { return FALSE; }
  for (I = 0; (1U << I) != Src; I++) { }
  Offset = Base + 32 * I;
  Con = REG (Offset + 0x30);
  Pitch = REG (Offset + 0x44) & 0xffff;
  Address = REG (Offset + 0xf40);
  if ((Con & (BIT9|BIT10|BIT23|BIT25|BIT28|BIT29)) ||
      ((Con >> 12 & 15) != 2 && (Con >> 12 & 15) != 3) ||
      REG (Offset + 0x38) != RECT || REG (Offset + 0x3c) || REG (Offset + 0x4c) ||
      (REG (Offset + 0x40) & 31) || !(REG (Offset + 0xc0) & 1) ||
      (Pitch != 4320 && Pitch != 4352) || (Address & 3) ||
      Address < FB || Address > FB + VRAM - PANEL_HEIGHT * Pitch) { return FALSE; }
  S->Address = Address;
  S->Pitch = Pitch / 4;
  S->Format = Con & (BIT24 | 0xf000);
  return TRUE;
}

STATIC BOOLEAN
Powered (VOID)
{
  UINT32 P = REG (SPM + 0x16c), Q = REG (SPM + 0x170);
  return P != MAX_UINT32 && Q != MAX_UINT32 && (P & Q & BIT20) &&
         !(REG (MMSYS + 0x100) & (BIT19|BIT30)) && !(REG (MMSYS + 0x110) & (BIT8|BIT12));
}

BOOLEAN
PanelProbe (PANEL_SURFACE *S)
{
  UINT32 Gate;
  if (!Powered () || (REG (DSI + 0x14) & 3) ||
      (REG (DSI + 0x1c) & 0x77fff) != (5U << 16 | PANEL_WIDTH)) { return FALSE; }
  Gate = REG (MMSYS + 0x100);
  return (!(Gate & BIT16) && Layer (OVL2, S)) || (!(Gate & BIT2) && Layer (OVL, S));
}

// Wait until (INTSTA & Mask) == Want, for at most 40 ms.
STATIC BOOLEAN
Wait (UINT32 Mask, UINT32 Want)
{
  UINT64 Start = Counter (), Budget = Frequency () / 25;
  UINT32 Status;
  do {
    Status = REG (DSI + 0xc);
    PANEL_STATE->Status = Status;
    if (Status == MAX_UINT32) { return FALSE; }
    if ((Status & Mask) == Want) { return TRUE; }
  } while (Counter () - Start < Budget);
  return FALSE;
}

BOOLEAN
PanelFlush (VOID)
{
  volatile PANEL_SHARED *P = PANEL_STATE;
  UINT32 Trigger;

  SYNC ();
  if (!Powered () || !Wait (BIT31, 0)) { P->Timeouts++; return FALSE; }
  REG (DSI + 0xc) = ~(UINT32)BIT2;       // Write zero to clear: TE.
  SYNC ();
  if (!Wait (BIT2 | BIT31, BIT2)) { P->Timeouts++; return FALSE; }
  Trigger = REG (MMSYS + 0xf0);
  if (Trigger == MAX_UINT32) { return FALSE; }
  REG (DSI + 0xc) = ~(UINT32)(BIT4 | BIT12);
  SYNC ();
  REG (MUTEX + 0x20) = 1;
  SYNC ();
  REG (MMSYS + 0xf0) = Trigger | BIT0;
  SYNC ();
  REG (DSI + 0x200) = 0x002c3909;
  REG (DSI + 0x60) = 1;
  SYNC ();
  REG (DSI) = 0;
  SYNC ();
  REG (DSI) = 1;
  SYNC ();
  P->Frames++;
  // The first hardware run displayed a complete picture without reporting a
  // clean completion, so count anomalies instead of giving up on the panel.
  if (!Wait (BIT4 | BIT31, BIT4)) { P->Timeouts++; }
  if (P->Status & BIT12) { P->Underruns++; }
  return TRUE;
}

// hal_kpd.h: MEM1 at +4, active low. Key 0 is volume up and key 1 volume down
// in the ares hw-init-map. Scanning is left as LK configured it.
BOOLEAN
PanelKeys (UINT32 *Down)
{
  UINT32 V = *(volatile UINT16 *)(UINTN)(KEYPAD + 4);
  *Down = 0;
  if (V == 0) { return FALSE; }          // Unclocked block, not 16 keys held.
  *Down = ~V & 3;
  return TRUE;
}
#endif
