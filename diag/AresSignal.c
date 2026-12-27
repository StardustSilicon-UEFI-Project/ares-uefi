/** @file  MT6893 P0.1 telemetry: an optional log descriptor and a finite WDT pulse.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Include/libfdt.h>
#include <Library/BaseMemoryLib.h>
#include "AresDiag.h"

#define LOG_SRAM       0x0011df00U
#define LOG_SIZE       0x100U
#define LOG_BUFFER     0x7ffbf000U
#define LOG_CAPACITY   0x40000U
#define LOG_VALID      BIT0
#define LOG_NEED_SAVE  BIT2
#define WDT_BASE       0x10007000U
#define WDT_ENABLE     BIT0
#define WDT_RELOAD     0x1971U
#define PULSE_SECONDS  12
#ifdef ARES_SHELL
#define PULSE_LIMIT(X) MIN ((X), 3U)  // DXE takes over the reloads.
#else
#define PULSE_LIMIT(X) (X)
#endif
#ifdef ARES_DISPLAY_RETRY
#define MAX_TIMING_SECONDS 90U
#elif defined (ARES_DISPLAY_RELAXED)
#define MAX_TIMING_SECONDS 70U
#else
#define MAX_TIMING_SECONDS 42U
#endif

STATIC inline VOID
Barrier (VOID)
{
  __asm__ volatile ("dsb sy" ::: "memory");
}

STATIC BOOLEAN
Property (CONST VOID *Dt, INT32 Node, CONST CHAR8 *Name, CONST VOID *Expected, UINTN Size)
{
  CONST VOID *P;
  INT32 Len;
  if (Node < 0) {
    return FALSE;
  }
  P = fdt_getprop (Dt, Node, Name, &Len);
  return (P != NULL) && (Len >= 0) && ((UINTN)Len == Size) && (CompareMem (P, Expected, Size) == 0);
}

#define MATCH(Dt, Node, Key, Value) Property (Dt, Node, Key, Value, sizeof (Value))

BOOLEAN
MatchRegion (CONST VOID *Dt, INT32 Node, CONST CHAR8 *Compatible, UINT32 Addr, UINT32 Size)
{
  CONST fdt32_t *Reg;
  INT32 Len;

  if ((Node < 0) || (fdt_node_check_compatible (Dt, Node, Compatible) != 0)) {
    return FALSE;
  }
  if ((fdt_getprop (Dt, Node, "status", &Len) != NULL) && !MATCH (Dt, Node, "status", "okay")) {
    return FALSE;
  }
  Reg = fdt_getprop (Dt, Node, "reg", &Len);
  return (Reg != NULL) && (Len == 16) && (Reg[0] == 0) && (Reg[2] == 0) &&
         (fdt32_to_cpu (Reg[1]) == Addr) && (fdt32_to_cpu (Reg[3]) == Size);
}

// Do NOT construct Linux MRDUMP records, arm DDR retention or request any
// boot mode. Those require state not established by this SEC-only port.
STATIC VOID
DescribeDump (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *Trace)
{
  STATIC CONST UINT8 Block[] = { 0x00, 0x11, 0xe0, 0x00, 0x00, 0x00, 0x20, 0x00 };
  Trace->DumpFlags = (MATCH (Dt, Chosen, "aee,enable", "mini") ? BIT0 : 0) |
                     (MATCH (Dt, Chosen, "mrdump,lk", "MRDUMP11") ? BIT1 : 0) |
                     (MATCH (Dt, Chosen, "mrdump,ddr_rsv", "yes") ? BIT2 : 0) |
                     (MATCH (Dt, Chosen, "mrdump,cblock", Block) ? BIT3 : 0);
}

// The log_store property is a raw little-endian pair, unlike mrdump,cblock.
// log_store_kernel.h + the captured 4.19 kernel agree on the two klog words
// at SRAM+0x0c+0x18. Only publish our own pre-zeroed 4K page to an already
// active log store. No flag changes, prior log replacement or storage access.
STATIC VOID
OfferTrace (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *Trace)
{
  STATIC CONST UINT32 Window[] = { LOG_SRAM, LOG_SIZE };
  volatile UINT32 *Sram = (volatile UINT32 *)(UINTN)LOG_SRAM;
  INT32 Node;
  UINT32 Flags;

  Trace->LogState = 1;  // No matching handoff.
  if ((Trace->DumpFlags != 15) || !MATCH (Dt, Chosen, "log_store", Window)) {
    return;
  }
  Node = fdt_path_offset (Dt, "/reserved-memory/mblock-6-log_store");
  if (!MatchRegion (Dt, Node, "mediatek,log_store", LOG_BUFFER, LOG_CAPACITY)) {
    return;
  }
  Trace->LogState = 2;  // Layout mismatch or SRAM unavailable.
  Barrier ();
  if ((Sram[0] != 0xabcd1234U) || (Sram[3] != 0x5678ef90U) ||
      (Sram[5] != LOG_BUFFER) || (Sram[6] != LOG_CAPACITY) ||
      (Sram[13] != 0xcdab3412U) || (Sram[14] != LOG_CAPACITY)) {
    return;
  }
  Flags = Sram[4];
  Trace->LogState = 3;  // Never force saving to flash.
  if (((Flags & (LOG_VALID | LOG_NEED_SAVE)) != (LOG_VALID | LOG_NEED_SAVE)) ||
      ((Flags & (BIT6 | BIT7 | BIT8)) != 0)) {
    return;
  }
  Trace->LogState = 4;  // Occupied, including a half-populated descriptor.
  if ((Sram[9] != 0) || (Sram[10] != 0)) {
    return;
  }
  Trace->LogState = 5;
  Barrier ();
  Sram[9] = (UINT32)(UINTN)Trace;
  Barrier ();
  Sram[10] = SIZE_4KB;
  Barrier ();
  if ((Sram[9] == (UINT32)(UINTN)Trace) && (Sram[10] == SIZE_4KB)) {
    Trace->LogState = 6; // Descriptor read back, NOT a persisted record.
  }
}

STATIC inline UINT64
Counter (VOID)
{
  UINT64 V;
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (V) :: "memory");
  return V;
}

// Keep phase boundaries in the fault report even with EDK II LTO.
STATIC __attribute__((noinline)) VOID
Pulse (volatile ARES_TRACE *Trace)
{
  volatile UINT32 *Wdt = (volatile UINT32 *)(UINTN)WDT_BASE;
  UINT64 Freq, Start, Now, Previous, Elapsed, Deadline;
  UINT32 Mode, Step, Stalled, LastStep = PULSE_SECONDS;

  Trace->Stage = ST_WDT;
  Barrier ();
  Mode = Wdt[0];
  Trace->Mode = Mode;
  if (((Mode & WDT_ENABLE) == 0) || (Mode == MAX_UINT32)) {
    Trace->Reason = WHY_WDT_MODE;
    return;
  }
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Freq));
  Trace->Frequency = Freq;
  if ((Freq < 1000000) || (Freq > 1000000000)) {
    Trace->Reason = WHY_TIMER;
    return;
  }
  Start = Counter ();
  Previous = Start;
  Stalled = 0;
  Trace->Stage = ST_PULSING;
  // At most 13 reloads (43 in the display timing build). A stalled counter
  // never produces another reload.
  // Do not 'catch up' after an unexpected counter jump or a long pause.
  for (Step = 0; Step <= PULSE_LIMIT (LastStep); Step++) {
    Deadline = (Step == 0) ? 1 : Freq * Step;
    do {
      Now = Counter ();
      Stalled = (Now == Previous) ? Stalled + 1 : 0;
      if ((Stalled >= 65536) || (Now < Previous)) {
        Trace->Reason = WHY_TIMER;
        return;
      }
      Previous = Now;
      Elapsed = Now - Start;
    } while (Elapsed < Deadline);
    Trace->Ticks = Elapsed;
    if (Elapsed - Deadline > Freq / 2) {
      Trace->Reason = WHY_TIMER;
      return;
    }
    Wdt[2] = WDT_RELOAD;  // RESTART; never write MODE, LENGTH, SWRST, NONRST.
    Barrier ();
    Trace->Kicks = Step + 1;
    if (Step == 0) {
      AresScreenShow (Trace);
#ifdef ARES_DISPLAY_TIMING
      LastStep = AresScreenTimingSeconds (Trace);
      if (LastStep > MAX_TIMING_SECONDS) { LastStep = 0; }
#endif
    }
#ifdef ARES_DISPLAY_RETRY
    else if (Step < LastStep) {
      AresScreenRetry (Trace, Step);
      LastStep = AresScreenTimingSeconds (Trace);
    }
#endif
  }
  Trace->Stage = ST_STOPPED;
}

__attribute__((noinline)) VOID
AresSignal (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *Trace)
{
  INT32 Node;
  DescribeDump (Dt, Chosen, Trace);
  Node = fdt_path_offset (Dt, "/watchdog@10007000");
  if (!MatchRegion (Dt, Node, "mediatek,mt6893-wdt", WDT_BASE, SIZE_4KB) ||
      (fdt_node_check_compatible (Dt, Node, "mediatek,toprgu") != 0)) {
    Trace->Reason = WHY_WDT_DT;
    return;
  }
  Trace->Stage = ST_LOG;
  OfferTrace (Dt, Chosen, Trace);
  Pulse (Trace);
  Barrier ();
}
