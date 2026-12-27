/** @file  SerialPortLib that prints the EDK II log on the panel, 67 x 63 cells.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "AresPanel.h"
#include <Library/SerialPortLib.h>

STATIC CONST UINT8 Font[95][19] = {
#include "AresFont.h"
};
#define COLUMNS  67U
#define ROWS     63U
#define CELL     38U

STATIC VOID
Clear (CONST PANEL_SURFACE *S, UINT32 Top, UINT32 Lines, UINT32 Rgb)
{
  UINT32 X, V = PanelPixel (S, Rgb);
  volatile UINT32 *D;
  for (; Lines--; Top++) {
    D = (volatile UINT32 *)(UINTN)S->Address + Top * S->Pitch;
    for (X = 0; X < PANEL_WIDTH; X++) { D[X] = V; }
  }
}

STATIC VOID
Glyph (CONST PANEL_SURFACE *S, UINT32 Col, UINT32 Row, UINT8 C, UINT32 Color)
{
  UINT32 X, Y;
  volatile UINT32 *D;
  if (C < 32 || C > 126) { return; }
  for (Y = 0; Y < CELL; Y++) {
    D = (volatile UINT32 *)(UINTN)S->Address + (Row * CELL + Y) * S->Pitch + 4 + Col * 16;
    for (X = 0; X < 16; X++) {
      if (Font[C - 32][Y / 2] & (128U >> (X / 2))) { D[X] = Color; }
    }
  }
}

STATIC BOOLEAN
Contains (CONST UINT8 *Buf, UINTN Len, CONST CHAR8 *Word)
{
  UINTN I, J;
  for (I = 0; I < Len; I++) {
    for (J = 0; Word[J] && I + J < Len && Buf[I + J] == (UINT8)Word[J]; J++) { }
    if (!Word[J]) { return TRUE; }
  }
  return FALSE;
}

RETURN_STATUS
EFIAPI
SerialPortInitialize (VOID)
{
  return RETURN_SUCCESS;
}

UINTN
EFIAPI
SerialPortWrite (IN UINT8 *Buffer, IN UINTN Bytes)
{
  volatile PANEL_SHARED *P = PANEL_STATE;
  PANEL_SURFACE S;
  UINTN I;
  UINT32 Back, Fore;
  BOOLEAN Line = FALSE;

  if (Buffer == NULL) { return 0; }
  if (!P->Panic && (Contains (Buffer, Bytes, "Exception at") || Contains (Buffer, Bytes, "ASSERT"))) {
    P->Panic = 1;
    if (P->Owned) { P->Row = 0; P->Column = 0; }  // Take the screen back from GOP.
  }
  if ((P->Owned && !P->Panic) || !PanelProbe (&S)) { return Bytes; }
  PanelKickWatchdog ();
  Back = P->Panic ? 0x500000 : 0;
  Fore = PanelPixel (&S, P->Panic ? 0xffffff : 0x8ae9ff);
  if (P->Row == 0 && P->Column == 0) { Clear (&S, 0, PANEL_HEIGHT, Back); }
  for (I = 0; I < Bytes; I++) {
    if (Buffer[I] == '\r') { continue; }
    if (Buffer[I] == '\n' || P->Column >= COLUMNS) {
      P->Column = 0;
      P->Row = (P->Row + 1) % ROWS;                // Wrap, never scroll.
      Clear (&S, P->Row * CELL, CELL, Back);
      if (P->Row + 1 < ROWS) { Clear (&S, (P->Row + 1) * CELL, CELL, Back); }
      Line = TRUE;
      if (Buffer[I] == '\n') { continue; }
    }
    Glyph (&S, P->Column++, P->Row, Buffer[I], Fore);
  }
  if (Line) { PanelFlush (); }
  return Bytes;
}

UINTN
EFIAPI
SerialPortRead (OUT UINT8 *Buffer, IN UINTN Bytes)
{
  return 0;
}

BOOLEAN
EFIAPI
SerialPortPoll (VOID)
{
  return FALSE;
}

RETURN_STATUS
EFIAPI
SerialPortSetControl (IN UINT32 Control)
{
  return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortGetControl (OUT UINT32 *Control)
{
  return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64 *BaudRate, IN OUT UINT32 *Depth, IN OUT UINT32 *Timeout,
  IN OUT EFI_PARITY_TYPE *Parity, IN OUT UINT8 *DataBits, IN OUT EFI_STOP_BITS_TYPE *StopBits
  )
{
  return RETURN_UNSUPPORTED;
}
