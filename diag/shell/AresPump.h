/** @file  A spare core that keeps the panel and watchdog alive under an OS.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_PUMP_H
#define ARES_PUMP_H
#include "AresPanel.h"
#include "AresTouchBox.h"

#define PUMP_CONTEXT  0x5354445541353521ULL

// The first six fields are read by AresPumpEntry.S.
typedef struct {
  UINT64         Ttbr0, Tcr, Mair, Sctlr, StackTop, CurrentEl;
  UINT64         Shadow;
  UINT32         ViewWidth, ViewRows;
  PANEL_SURFACE  Panel;
  UINT64         Touch;          // ARES_TOUCH_BOX.
} PUMP_ARGS;

VOID       PanelRotate (CONST PANEL_SURFACE *Panel, CONST UINT32 *Shadow, UINT32 Width, UINT32 Top, UINT32 Bottom);
ARES_TOUCH_BOX *TouchStart (UINT32 Width, UINT32 Height);
EFI_STATUS PumpStart (EFI_HANDLE Image, CONST PANEL_SURFACE *Panel, UINT32 *Shadow, UINT32 Width, UINT32 Rows);
#endif
