/** @file  Ares P0.2 preserves the little-endian P0.1 prefix.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef STARDUST_ARES_DIAG_H
#define STARDUST_ARES_DIAG_H

#define ARES_TRACE_OFFSET    0x60000
#define ARES_HOB_OFFSET      0x61000
#define ARES_HOB_LIMIT       0x70000
#define ARES_FV_OFFSET       0x80000
#define ARES_FD_LENGTH       0x300000
#define ARES_TRACE_BYTES     0x100
#define ARES_ARMED           0x200
#define ARES_IRQ_STACK_TOP   0x74000
#define ARES_TRACE_MAGIC     0x3147424453455241  // ARESDBG1
#define ARES_HOB_MAGIC       0x214b4f424f484950  // PIHOBOK!
#define ARES_TRAP_MAGIC      0x2150415254535241  // ARSTRAP!

#define ST_ENTRY             1
#define ST_RELOCATING        2
#define ST_CHECKING_DT       3
#define ST_DT_COPIED         4
#define ST_BOARD             5
#define ST_HOB               6
#define ST_LOG               7
#define ST_WDT               8
#define ST_PULSING           9
#define ST_STOPPED           10
#define ST_VIRT              11

#define WHY_OK               0
#define WHY_POINTER          1
#define WHY_RELOCATION       2
#define WHY_HEADER           3
#define WHY_LENGTH           4
#define WHY_STRUCTURE        5
#define WHY_COMPATIBLE       6
#define WHY_MEMORY           7
#define WHY_HOB              8
#define WHY_GUARD            9
#define WHY_WDT_DT           10
#define WHY_WDT_MODE         11
#define WHY_TIMER            12
#define WHY_VECTOR           13

#ifndef __ASSEMBLER__
typedef struct {
  UINT64  Magic;        // 0x00
  UINT64  Bytes;
  UINT64  Fd;
  UINT64  Original;
  UINT64  El;           // 0x20
  UINT64  Stage;
  UINT64  Reason;
  UINT64  Total;
  UINT64  Copied;       // 0x40
  UINT64  RegCount;
  UINT64  Hob;
  UINT64  HobOk;
  UINT64  DumpFlags;    // 0x60: mini=1, MRDUMP11=2, DDR declared=4, cblock matches=8
  UINT64  LogState;
  UINT64  Mode;
  UINT64  Frequency;
  UINT64  Kicks;        // 0x80
  UINT64  Ticks;
  UINT64  Sctlr;
  UINT64  PrevVbar;
  UINT64  PrevDaif;     // 0xa0
  UINT64  Vector;
  UINT64  Esr;
  UINT64  Elr;
  UINT64  Far;          // 0xc0
  UINT64  Spsr;
  UINT64  ExceptionSp;
  UINT64  ExceptionLr;
  UINT64  Trap;         // 0xe0: commit last, never implies persistence
  UINT64  Reserved[3];
} ARES_TRACE;

STATIC_ASSERT (sizeof (ARES_TRACE) == ARES_TRACE_BYTES, "trace size");
STATIC_ASSERT (OFFSET_OF (ARES_TRACE, Stage) == 0x28, "stage offset");
STATIC_ASSERT (OFFSET_OF (ARES_TRACE, Sctlr) == 0x90, "SCTLR offset");
STATIC_ASSERT (OFFSET_OF (ARES_TRACE, Vector) == 0xa8, "vector offset");
STATIC_ASSERT (OFFSET_OF (ARES_TRACE, Trap) == 0xe0, "exception offset");
BOOLEAN MatchRegion (CONST VOID *Dt, INT32 Node, CONST CHAR8 *Compatible, UINT32 Addr, UINT32 Size);
VOID AresScreenArm (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *Trace);
VOID AresScreenShow (volatile ARES_TRACE *Trace);
#ifdef ARES_DISPLAY_TIMING
UINT32 AresScreenTimingSeconds (volatile ARES_TRACE *Trace);
#ifdef ARES_DISPLAY_RETRY
VOID AresScreenRetry (volatile ARES_TRACE *Trace, UINT32 Second);
#endif
#endif
#endif
#endif
