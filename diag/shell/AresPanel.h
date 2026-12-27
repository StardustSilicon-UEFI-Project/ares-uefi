/** @file  ares panel handoff, on-screen log and hardware watchdog helpers.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_PANEL_H
#define ARES_PANEL_H
#include <Uefi.h>

#define PANEL_WIDTH   1080U
#define PANEL_HEIGHT  2400U
// AresEntry.S accepts only this FD base on ares. The page is cleared there and
// the first 0x300 bytes belong to the SEC trace.
#define PANEL_STATE   ((volatile PANEL_SHARED *)(UINTN)0x400e0300)

typedef struct {
  UINT32  Address, Pitch, Format;  // Pitch in pixels.
} PANEL_SURFACE;

typedef struct {
  UINT32  Row, Column;    // On-screen log cursor, shared by all modules.
  UINT32  Owned;          // GOP owns the screen, ordinary log lines are dropped.
  UINT32  Panic;          // An exception or ASSERT took the screen back.
  UINT32  Frames;
  UINT32  Status;         // Last DSI_INTSTA.
  UINT32  Timeouts, Underruns;
  UINT32  HighFree;       // SEC found ARES_HIGH_* clear of every fixed carveout.
  UINT32  HighMb;         // High memory published to DXE.
  UINT32  UfsStep, UfsDetail;
  UINT32  GopLow, GopHigh;  // Shadow frame buffer the OS draws into.
  UINT32  PumpRet;        // PSCI CPU_ON result.
  UINT32  PumpBeats;      // Counts loops of the spare core.
  UINT32  PumpContext;    // 1: context_id arrived, 2: it was lost.
  UINT32  Reserved;
  UINT32  PumpFault;      // ESR, written by AresPumpEntry.S at +0x48.
  UINT32  TouchLow, TouchHigh;  // ARES_TOUCH_BOX.
} PANEL_SHARED;

BOOLEAN PanelProbe (PANEL_SURFACE *Surface);
UINT32  PanelPixel (CONST PANEL_SURFACE *Surface, UINT32 Rgb);
BOOLEAN PanelFlush (VOID);
VOID    PanelKickWatchdog (VOID);
BOOLEAN PanelKeys (UINT32 *Down);  // BIT0 volume up, BIT1 volume down.
#endif
