/** @file  Starts the frame pump core in reserved memory with private tables.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "AresPump.h"
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include "AresGic.h"
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/LoadedImage.h>

#define STACK_BYTES   SIZE_16KB
#define TABLE_PAGES   48U
#define ATTR_DEVICE   0U
#define ATTR_NC       1U
#define ATTR_WB       3U
#define PUMP_MAIR     0xffbb4400ULL     // Same indexes as ArmMmuLib.
#define NO_EXECUTE    (BIT53 | BIT54)
#define PSCI_CPU_ON   0xc4000003ULL

STATIC_ASSERT (OFFSET_OF (PANEL_SHARED, PumpFault) == 0x48, "AresPumpEntry.S");
STATIC_ASSERT (sizeof (PUMP_ARGS) <= 128, "AresPumpEntry.S");

extern UINT8 AresPumpArgs[];
VOID AresPumpEntry (VOID);

STATIC UINT64  *mTables;
STATIC UINT32  mUsed;
STATIC UINT64  mUser;

// View x runs down the panel, view y runs from its right edge to the left.
VOID
PanelRotate (CONST PANEL_SURFACE *Panel, CONST UINT32 *Shadow, UINT32 Width, UINT32 Top, UINT32 Bottom)
{
  UINT32          X, Y, Pixel;
  CONST UINT32    *S;
  volatile UINT32 *D;
  for (Y = 0; Y < PANEL_HEIGHT; Y++) {
    S = Shadow + Top * Width + Y / 2;
    D = (volatile UINT32 *)(UINTN)Panel->Address + Y * Panel->Pitch;
    for (X = Top; X < Bottom; X++, S += Width) {
      Pixel = PanelPixel (Panel, *S);
      D[PANEL_WIDTH - 1 - 2 * X] = Pixel;
      D[PANEL_WIDTH - 2 - 2 * X] = Pixel;
    }
  }
}

STATIC VOID
Pause (UINT32 Ms)
{
  UINT64 Start = ARES_MRS ("cntvct_el0"), Rate = ARES_MRS ("cntfrq_el0");
  if (Rate == 0) { Rate = 13000000; }
  while (ARES_MRS ("cntvct_el0") - Start < Rate / 1000 * Ms) { }
}

#ifdef ARES_SHELL_SIM
#define TOUCH_UP   0x10U
#define SIM_TOUCH  0x79dff004U    // BIT31 down, x << 16, y: poked by the QEMU test.
#else
STATIC VOID
TouchDelay (UINT32 Us)
{
  UINT64 Start = ARES_MRS ("cntvct_el0"), Rate = ARES_MRS ("cntfrq_el0");
  if (Rate == 0) { Rate = 13000000; }
  if (Us >= 1000) { PanelKickWatchdog (); }
  while (ARES_MRS ("cntvct_el0") - Start < Rate * Us / 1000000 + 1) { }
}
#define T_RD32(A)     (*(volatile UINT32 *)(UINTN)(A))
#define T_WR32(A, V)  do { *(volatile UINT32 *)(UINTN)(A) = (V); __asm__ volatile ("dsb sy" ::: "memory"); } while (0)
#define T_RD16(A)     (*(volatile UINT16 *)(UINTN)(A))
#define T_WR16(A, V)  do { *(volatile UINT16 *)(UINTN)(A) = (UINT16)(V); __asm__ volatile ("dsb sy" ::: "memory"); } while (0)
#define T_RD8(A)      (*(volatile UINT8 *)(UINTN)(A))
#define T_WR8(A, V)   do { *(volatile UINT8 *)(UINTN)(A) = (UINT8)(V); __asm__ volatile ("dsb sy" ::: "memory"); } while (0)
#define T_US(U)       TouchDelay (U)
#define T_LOG(...)    DEBUG ((DEBUG_ERROR, __VA_ARGS__))
#include "AresTouch.h"
#endif

// Boot core: power the controller and create the mailbox the OS can reach.
ARES_TOUCH_BOX *
TouchStart (UINT32 Width, UINT32 Height)
{
  ARES_TOUCH_BOX *Box = AllocateRuntimePages (1);
  if (Box == NULL) { return NULL; }
  ZeroMem (Box, SIZE_4KB);
  Box->Magic  = ARES_TOUCH_MAGIC;
  Box->Width  = Width;
  Box->Height = Height;
#ifdef ARES_SHELL_SIM
  *(volatile UINT32 *)(UINTN)SIM_TOUCH = 0;
  *(volatile UINT32 *)(UINTN)(SIM_TOUCH + 4) = 0;
  Box->Step = TOUCH_UP;
#else
  Box->Step = TouchPower (&Box->Detail);
#endif
  DEBUG ((DEBUG_ERROR, "ares touch: power step %x detail %x\n", Box->Step, Box->Detail));
  PANEL_STATE->TouchLow  = (UINT32)(UINTN)Box;
  PANEL_STATE->TouchHigh = (UINT32)((UINTN)Box >> 32);
  return Box;
}

// Spare core, once per frame.
STATIC VOID
TouchService (volatile ARES_TOUCH_BOX *Box)
{
  UINT32 Count = 0, Error = 0, I;
  UINT32 Id[ARES_TOUCH_POINTS], X[ARES_TOUCH_POINTS], Y[ARES_TOUCH_POINTS];
  if (Box->Step != TOUCH_UP) { return; }
#ifdef ARES_SHELL_SIM
  for (I = 0; I < 2; I++) {                    // Two simulated fingers.
    UINT32 Word = *(volatile UINT32 *)(UINTN)(SIM_TOUCH + 4 * I);
    if (Word & BIT31) { Id[Count] = I; X[Count] = (Word >> 16) & 0x7fff; Y[Count++] = Word & 0xffff; }
  }
#else
  TOUCH_REPORT Report;
  UINT32       R = TouchPoll (&Report);
  if (R != TOUCH_UP) {
    Error = R;                                 // Counts as lifted.
  } else {
    for (I = 0; I < Report.Count && I < ARES_TOUCH_POINTS; I++) {
      Id[I] = Report.Point[I].Id;              // Same rotation as PanelRotate.
      X[I]  = Report.Point[I].Y / 32;
      Y[I]  = (PANEL_WIDTH - 1 - Report.Point[I].X / 16) / 2;
    }
    Count = I;
  }
#endif
  Box->Seq++;
  __asm__ volatile ("dmb ish" ::: "memory");
  Box->Polls++;
  if (Error != 0) { Box->Errors++; Box->LastError = Error; }
  Box->Count = Count;
  for (I = 0; I < Count; I++) {
    Box->Point[I].Id = Id[I];
    Box->Point[I].X  = X[I];
    Box->Point[I].Y  = Y[I];
  }
  if (Count != 0) { Box->X = X[0]; Box->Y = Y[0]; }
  __asm__ volatile ("dmb ish" ::: "memory");
  Box->Seq++;
}

// Runs on the spare core, in the copied image, forever.
VOID
AresPumpMain (UINT64 Context, CONST PUMP_ARGS *Args)
{
  volatile PANEL_SHARED *P = PANEL_STATE;
  UINT64                A, End = Args->Shadow + (UINT64)Args->ViewWidth * Args->ViewRows * 4;

  P->PumpContext = (Context == PUMP_CONTEXT) ? 1 : 2;
  while (TRUE) {
    P->PumpBeats++;
    PanelKickWatchdog ();
    if (Args->Touch != 0) { TouchService ((volatile ARES_TOUCH_BOX *)(UINTN)Args->Touch); }
    if (!P->Owned || P->Panic) { Pause (2); continue; }
    // The OS may map the buffer cached or write-combined; this handles both.
    for (A = Args->Shadow; A < End; A += 64) { __asm__ volatile ("dc civac, %0" :: "r" (A) : "memory"); }
    __asm__ volatile ("dsb sy" ::: "memory");
    PanelRotate (&Args->Panel, (CONST UINT32 *)(UINTN)Args->Shadow, Args->ViewWidth, 0, Args->ViewRows);
    if (P->Panic) { continue; }
    PanelFlush ();
#ifdef ARES_SHELL_SIM
    Pause (30);
#endif
  }
}

STATIC UINT64 *
NextTable (UINT64 *Entry)
{
  if (*Entry == 0) {
    if (mUsed == TABLE_PAGES) { return NULL; }
    *Entry = (UINT64)(UINTN)(mTables + 512 * mUsed++) | 3;
  }
  return (UINT64 *)(UINTN)(*Entry & 0xfffffff000ULL);
}

// 4 KiB pages only: nothing outside the listed ranges may be speculated into.
STATIC BOOLEAN
Map (UINT64 Base, UINT64 Size, UINT32 Attr, BOOLEAN Code)
{
  UINT64 A, *T;
  for (A = Base & ~0xfffULL; A < Base + Size; A += SIZE_4KB) {
    T = NextTable (&mTables[(A >> 30) & 511]);
    if (T != NULL) { T = NextTable (&T[(A >> 21) & 511]); }
    if (T == NULL) { return FALSE; }
    T[(A >> 12) & 511] = A | 3 | BIT10 | (3 << 8) | (Attr << 2) | mUser | (Code ? 0 : NO_EXECUTE);
  }
  return TRUE;
}

STATIC INT64
CpuOn (UINT64 Mpidr, UINT64 Entry, BOOLEAN Hvc)
{
  register UINT64 X0 __asm__ ("x0") = PSCI_CPU_ON;
  register UINT64 X1 __asm__ ("x1") = Mpidr;
  register UINT64 X2 __asm__ ("x2") = Entry;
  register UINT64 X3 __asm__ ("x3") = PUMP_CONTEXT;
#define CLOBBERS "x4","x5","x6","x7","x8","x9","x10","x11","x12","x13","x14","x15","x16","x17","memory"
  if (Hvc) {
    __asm__ volatile ("hvc #0" : "+r" (X0), "+r" (X1), "+r" (X2), "+r" (X3) :: CLOBBERS);
  } else {
    __asm__ volatile ("smc #0" : "+r" (X0), "+r" (X1), "+r" (X2), "+r" (X3) :: CLOBBERS);
  }
  return (INT64)X0;
}

EFI_STATUS
PumpStart (EFI_HANDLE Image, CONST PANEL_SURFACE *Panel, UINT32 *Shadow, UINT32 Width, UINT32 Rows)
{
  volatile PANEL_SHARED     *P = PANEL_STATE;
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;
  EFI_STATUS                Status;
  PUMP_ARGS                 Args;
  UINT64                    Self, Core, El = ARES_MRS ("CurrentEL");
  UINT8                     *Region, *Copy;
  UINTN                     CopyBytes, Bytes;
  INT64                     Ret;
  UINT32                    I;
  BOOLEAN                   Ok, Hvc = FALSE;

  Status = gBS->HandleProtocol (Image, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (EFI_ERROR (Status)) { return Status; }
  CopyBytes = ALIGN_VALUE ((UINTN)Loaded->ImageSize, SIZE_4KB);
  Bytes = CopyBytes + STACK_BYTES + TABLE_PAGES * SIZE_4KB;
  Region = AllocateReservedPages (EFI_SIZE_TO_PAGES (Bytes));
  if (Region == NULL) { return EFI_OUT_OF_RESOURCES; }
  ZeroMem (Region, Bytes);
  Copy = Region;
  CopyMem (Copy, Loaded->ImageBase, (UINTN)Loaded->ImageSize);
  mTables = (UINT64 *)(Region + CopyBytes + STACK_BYTES);
  mUsed = 1;
  mUser = (El == 8) ? BIT6 : 0;      // AP[1] is RES1 at EL2, user access at EL1.

  ZeroMem (&Args, sizeof (Args));
  Ok = Map ((UINTN)Copy, CopyBytes, ATTR_WB, TRUE) &&
       Map ((UINTN)Copy + CopyBytes, STACK_BYTES, ATTR_WB, FALSE) &&
       Map ((UINTN)Shadow, (UINT64)Width * Rows * 4, ATTR_WB, FALSE) &&
       Map ((UINTN)PANEL_STATE, sizeof (PANEL_SHARED), ATTR_WB, FALSE) &&
       Map (Panel->Address, (UINT64)Panel->Pitch * PANEL_HEIGHT * 4, ATTR_NC, FALSE);
  if (P->TouchLow != 0 || P->TouchHigh != 0) {
    Args.Touch = P->TouchLow | ((UINT64)P->TouchHigh << 32);
    Ok = Ok && Map (Args.Touch, SIZE_4KB, ATTR_WB, FALSE);
  }
#ifdef ARES_SHELL_SIM
  Ok = Ok && Map (SIM_TOUCH, 4, ATTR_NC, FALSE);
#else
  Ok = Ok && Map (T_SPI, SIZE_4KB, ATTR_DEVICE, FALSE) &&
       Map (0x10006000, SIZE_8KB, ATTR_DEVICE, FALSE) &&   // SPM, WDT
       Map (0x1400e000, SIZE_4KB, ATTR_DEVICE, FALSE) &&         // DSI0
       Map (0x14116000, SIZE_8KB, ATTR_DEVICE, FALSE);           // MMSYS, MUTEX
#endif
  if (!Ok) { FreePages (Region, EFI_SIZE_TO_PAGES (Bytes)); return EFI_OUT_OF_RESOURCES; }

  Args.Ttbr0     = (UINTN)mTables;
  // 39-bit VA, 40-bit PA, 4 KiB, write-back inner-shareable walks.
  Args.Tcr       = 25 | BIT8 | BIT10 | (3 << 12) |
                   ((El == 8) ? (BIT31 | BIT23 | (2ULL << 16)) : (BIT23 | (2ULL << 32)));
  Args.Mair      = PUMP_MAIR;
  Args.Sctlr     = (El == 8) ? ARES_MRS ("sctlr_el2") : ARES_MRS ("sctlr_el1");
  Args.StackTop  = (UINTN)Copy + CopyBytes + STACK_BYTES;
  Args.CurrentEl = El;
  Args.Shadow    = (UINTN)Shadow;
  Args.ViewWidth = Width;
  Args.ViewRows  = Rows;
  CopyMem (&Args.Panel, Panel, sizeof (*Panel));
  CopyMem (Copy + (AresPumpArgs - (UINT8 *)Loaded->ImageBase), &Args, sizeof (Args));
  // The core starts with its caches off.
  WriteBackInvalidateDataCacheRange (Region, Bytes);
  InvalidateInstructionCacheRange (Copy, CopyBytes);

  Self = ARES_MRS ("mpidr_el1") & 0xff00ffffffULL;
#ifdef ARES_SHELL_SIM
  Core = Self ^ 1;
  Hvc  = (El == 4);
#else
  Core = (Self == 0x300) ? 0x200 : 0x300;   // The A55 cores are 0x000 to 0x300.
#endif
  P->PumpBeats = 0;
  P->PumpContext = 0;
  P->PumpFault = 0;
  Ret = CpuOn (Core, (UINTN)Copy + ((UINTN)AresPumpEntry - (UINTN)Loaded->ImageBase), Hvc);
  P->PumpRet = (UINT32)Ret;
  for (I = 0; Ret == 0 && I < 500 && P->PumpBeats < 3; I++) { Pause (1); }
  DEBUG ((DEBUG_ERROR, "ares pump: core %Lx from %Lx EL%Ld, CPU_ON %Ld, beats %u, context %a, fault %08x, at %p\n",
    Core, Self, El >> 2, Ret, P->PumpBeats,
    P->PumpContext == 1 ? "kept" : P->PumpContext == 2 ? "LOST" : "-", P->PumpFault, Copy));
  // Never free the region after CPU_ON: a late core would run freed memory.
  return P->PumpBeats >= 3 ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}
