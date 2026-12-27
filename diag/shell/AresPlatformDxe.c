/** @file  ares GOP, volume-key console input and hardware watchdog reload.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "AresPanel.h"
#include <Guid/ConsoleInDevice.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FrameBufferBltLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Cpu.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextIn.h>
#include "AresGic.h"
#include "AresPump.h"

#define TICK_100NS   500000U   // 50 ms
// Landscape at 2x: the console needs 80 columns, 1080 px portrait has 67.
// Hold the phone with its top edge to the left. The last rows are a status bar.
#define VIEW_WIDTH   (PANEL_HEIGHT / 2)
#define VIEW_ROWS    (PANEL_WIDTH / 2)
#define VIEW_HEIGHT  500U
#define GOP_BYTES    (VIEW_WIDTH * VIEW_HEIGHT * 4)
#define SHADOW_BYTES (VIEW_WIDTH * VIEW_ROWS * 4)

STATIC CONST UINT8 Font[95][19] = {
#include "AresFont.h"
};

typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} ARES_PATH;

STATIC ARES_PATH mPath = {
  { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x3b8f3d0e, 0x51c2, 0x4b0b, { 0x9a, 0x55, 0x1d, 0x0e, 0x68, 0x93, 0xa7, 0xe5 } } },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

// Volume up replaces the typed text with the next entry, volume down is Enter.
STATIC CONST CHAR8 *CONST mCommands[] = {
  "ver", "map -r", "ls fs0:\\EFI\\Boot", "fs0:\\EFI\\Boot\\bootaa64.efi",
  "memmap", "devices", "drivers", "mode", "cls", "help", "reset"
};

STATIC PANEL_SURFACE          mPanel;
STATIC UINT32                 *mShadow;
STATIC FRAME_BUFFER_CONFIGURE *mBlt;
STATIC UINT32                 mTop = VIEW_ROWS, mBottom;  // Dirty rows.
STATIC UINT32                 mTick, mHeld, mCommand, mTyped;
STATIC CHAR16                 mQueue[64];
STATIC UINT32                 mRead, mWrite;
STATIC BOOLEAN                mDrawn;
STATIC BOOLEAN                mPump;          // The spare core sends the frames.
STATIC UINT32                 mBeats;
STATIC volatile ARES_TOUCH_BOX *mTouch;

STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION mInfo = {
  0, VIEW_WIDTH, VIEW_HEIGHT, PixelBlueGreenRedReserved8BitPerColor, { 0 }, VIEW_WIDTH
};
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE mMode = { 1, 0, &mInfo, sizeof (mInfo), 0, GOP_BYTES };

STATIC EFI_STATUS EFIAPI
QueryMode (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, UINT32 Mode, UINTN *Size,
           EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info)
{
  if (Mode != 0 || Size == NULL || Info == NULL) { return EFI_INVALID_PARAMETER; }
  *Info = AllocateCopyPool (sizeof (mInfo), &mInfo);
  if (*Info == NULL) { return EFI_OUT_OF_RESOURCES; }
  *Size = sizeof (mInfo);
  return EFI_SUCCESS;
}

STATIC VOID
Dirty (UINTN Top, UINTN Rows)
{
  EFI_TPL Old = gBS->RaiseTPL (TPL_NOTIFY);
  mTop = MIN (mTop, (UINT32)Top);
  mBottom = MAX (mBottom, (UINT32)(Top + Rows));
  gBS->RestoreTPL (Old);
}

STATIC EFI_STATUS EFIAPI
SetMode (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, UINT32 Mode)
{
  if (Mode != 0) { return EFI_UNSUPPORTED; }
  mDrawn = TRUE;
  ZeroMem (mShadow, GOP_BYTES);
  Dirty (0, VIEW_HEIGHT);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Blt (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Buffer,
     EFI_GRAPHICS_OUTPUT_BLT_OPERATION Op, UINTN Sx, UINTN Sy, UINTN Dx, UINTN Dy,
     UINTN Width, UINTN Height, UINTN Delta)
{
  EFI_STATUS Status;
  EFI_TPL    Old = gBS->RaiseTPL (TPL_NOTIFY);
  Status = FrameBufferBlt (mBlt, Buffer, Op, Sx, Sy, Dx, Dy, Width, Height, Delta);
  gBS->RestoreTPL (Old);
  if (!EFI_ERROR (Status) && Op != EfiBltVideoToBltBuffer) {
    mDrawn = TRUE;
    Dirty (Dy, Height);
  }
  return Status;
}

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL mGop = { QueryMode, SetMode, Blt, &mMode };

STATIC VOID
Queue (CHAR16 C)
{
  if (mWrite - mRead < ARRAY_SIZE (mQueue)) { mQueue[mWrite++ % ARRAY_SIZE (mQueue)] = C; }
}

STATIC EFI_STATUS EFIAPI
KeyReset (EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, BOOLEAN Extended)
{
  mRead = mWrite;
  mTyped = 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
ReadKey (EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key)
{
  EFI_STATUS Status = EFI_NOT_READY;
  EFI_TPL    Old;
  if (Key == NULL) { return EFI_INVALID_PARAMETER; }
  Old = gBS->RaiseTPL (TPL_NOTIFY);
  if (mRead != mWrite) {
    Key->ScanCode = SCAN_NULL;
    Key->UnicodeChar = mQueue[mRead++ % ARRAY_SIZE (mQueue)];
    Status = EFI_SUCCESS;
  }
  gBS->RestoreTPL (Old);
  return Status;
}

STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL mKeys = { KeyReset, ReadKey, NULL };

STATIC VOID EFIAPI
KeyWait (EFI_EVENT Event, VOID *Context)
{
  if (mRead != mWrite) { gBS->SignalEvent (Event); }
}

STATIC VOID
PollKeys (VOID)
{
  UINT32      Down, Pressed;
  CONST CHAR8 *P;
  if (!PanelKeys (&Down)) { return; }
  Pressed = Down & ~mHeld;
  mHeld = Down;
  if (Pressed & BIT0) {
    for (; mTyped; mTyped--) { Queue (CHAR_BACKSPACE); }
    for (P = mCommands[mCommand++ % ARRAY_SIZE (mCommands)]; *P; P++, mTyped++) { Queue (*P); }
  } else if (Pressed & BIT1) {
    Queue (CHAR_CARRIAGE_RETURN);
    mTyped = 0;
  }
}

// Uptime proves refresh; the rest separates timeout, underrun and key faults.
STATIC VOID
StatusBar (VOID)
{
  volatile PANEL_SHARED *P = PANEL_STATE;
  CHAR8  Text[VIEW_WIDTH / 8 + 1];
  UINT32 X, Y, I, *D;
  AsciiSPrint (Text, sizeof (Text),
    " Stardust | up %us | fr %u T%u U%u DSI %x | key %x | +%uM | UFS %x:%x | A55 %a %d ctx%u %x #%u | TP %x:%x #%u E%u:%x n%u %u,%u",
    mTick / 20, P->Frames, P->Timeouts, P->Underruns, P->Status, mHeld, P->HighMb, P->UfsStep, P->UfsDetail,
    mPump ? "ON" : "OFF", (INT32)P->PumpRet, P->PumpContext, P->PumpFault, P->PumpBeats,
    mTouch ? mTouch->Step : 0, mTouch ? mTouch->Detail : 0, mTouch ? mTouch->Polls : 0, mTouch ? mTouch->Errors : 0,
    mTouch ? mTouch->LastError : 0, mTouch ? mTouch->Count : 0, mTouch ? mTouch->X : 0, mTouch ? mTouch->Y : 0);
  for (Y = VIEW_HEIGHT; Y < VIEW_ROWS; Y++) {
    D = mShadow + Y * VIEW_WIDTH;
    for (X = 0; X < VIEW_WIDTH; X++) { D[X] = 0x203040; }
  }
  for (I = 0; Text[I] != 0; I++) {
    if (Text[I] < 32 || Text[I] > 126) { continue; }
    for (Y = 0; Y < 19; Y++) {
      D = mShadow + (VIEW_HEIGHT + 10 + Y) * VIEW_WIDTH + I * 8;
      for (X = 0; X < 8; X++) {
        if (Font[Text[I] - 32][Y] & (128U >> X)) { D[X] = 0xffcc55; }
      }
    }
  }
}

STATIC VOID EFIAPI
Tick (EFI_EVENT Event, VOID *Context)
{
  UINT32          Top, Bottom;
  EFI_TPL         Old;

  PanelKickWatchdog ();
  // Only a live timer may take the screen; until then the log stays visible.
  if (mDrawn) { PANEL_STATE->Owned = 1; }
  Old = gBS->RaiseTPL (TPL_NOTIFY);
  PollKeys ();
  // Once a second resend everything: covers direct frame buffer writes and is
  // the continuous refresh the SEC build never demonstrated.
  if (++mTick % 20 == 0) {
    // No beat for a second: the boot core sends the frames again.
    if (mPump && PANEL_STATE->PumpBeats == mBeats) { mPump = FALSE; }
    mBeats = PANEL_STATE->PumpBeats;
    StatusBar ();
    mTop = 0;
    mBottom = VIEW_ROWS;
  }
  else if (mPump && mTick % 4 == 0) { StatusBar (); }   // Live touch position.
  Top = mTop; Bottom = MIN (mBottom, VIEW_ROWS);
  mTop = VIEW_ROWS; mBottom = 0;
  gBS->RestoreTPL (Old);
  if (mPump || Top >= Bottom || !PANEL_STATE->Owned || PANEL_STATE->Panic) { return; }
  PanelRotate (&mPanel, mShadow, VIEW_WIDTH, Top, Bottom);
  PanelFlush ();
}

STATIC VOID EFIAPI
CountTick (EFI_EVENT Event, VOID *Context)
{
  ++*(volatile UINT32 *)Context;
}

STATIC VOID
Spin (UINT32 Ms)
{
  UINT64 Start = ARES_MRS ("cntvct_el0"), Ticks = ARES_MRS ("cntfrq_el0") / 1000 * Ms;
  while (ARES_MRS ("cntvct_el0") - Start < Ticks) { }
}

// Refresh and watchdog reload both hang off the timer interrupt. Prove it
// repeats before the console takes over, or hold the evidence for a photo.
STATIC VOID
TimerSelfTest (VOID)
{
  volatile UINT32 Count = 0;
  UINT32          Second;
  UINT64          Dist = PcdGet64 (PcdGicDistributorBase);
  EFI_EVENT       Event;
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, CountTick, (VOID *)&Count, &Event))) {
    return;
  }
  gBS->SetTimer (Event, TimerPeriodic, 200000);   // 20 ms
  Spin (1000);
  gBS->CloseEvent (Event);
  DEBUG ((DEBUG_ERROR, "ares timer self-test: %d ticks in 1 s\n", Count));
  if (Count >= 5) { return; }
  AresGicReport ("timer dead", Dist, AresGicr (PcdGet64 (PcdGicRedistributorsBase)));
  DEBUG ((DEBUG_ERROR, " DAIF %Lx ISR %Lx CNTV_CTL %Lx CVAL-CNT %Ld FRQ %Ld\n",
    ARES_MRS ("daif"), ARES_MRS ("isr_el1"), ARES_MRS ("cntv_ctl_el0"),
    (INT64)(ARES_MRS ("cntv_cval_el0") - ARES_MRS ("cntvct_el0")), ARES_MRS ("cntfrq_el0")));
  if (((ARES_MRS ("CurrentEL") >> 2) & 3) == 2) {
    DEBUG ((DEBUG_ERROR, " HCR_EL2 %Lx\n", ARES_MRS ("hcr_el2")));
  }
  DEBUG ((DEBUG_ERROR, "TIMER DEAD: take a photo now, held for 120 s\n"));
  for (Second = 0; Second < 120; Second++) { PanelKickWatchdog (); Spin (1000); }
}

// Must match AresDispatch.c, which checked the range against this boot's tree.
#define HIGH_BASE  0x140000000ULL
#ifdef ARES_SHELL_SIM
#define HIGH_SIZE  0x080000000ULL   // The simulated disk sits above.
#else
#define HIGH_SIZE  0x100000000ULL
#endif

STATIC VOID
AddHighMemory (VOID)
{
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  volatile UINT64       *P;
  UINT64                A, Saved;
  EFI_STATUS            Status;

  if (PANEL_STATE->HighFree != 1) {
    DEBUG ((DEBUG_ERROR, "ares: high memory not verified, staying low\n"));
    return;
  }
  Status = gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&Cpu);
  if (!EFI_ERROR (Status)) { Status = Cpu->SetMemoryAttributes (Cpu, HIGH_BASE, HIGH_SIZE, EFI_MEMORY_WB); }
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "ares: high memory map failed %r\n", Status));
    return;
  }
  // Prove it is RAM before the allocator prefers it for everything.
  for (A = HIGH_BASE; A < HIGH_BASE + HIGH_SIZE; A += SIZE_64MB) {
    P = (volatile UINT64 *)(UINTN)A;
    Saved = *P;
    *P = ~A;
    WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)A, 64);
    if (*P != ~A) {
      DEBUG ((DEBUG_ERROR, "ares: no RAM at %Lx\n", A));
      return;
    }
    *P = Saved;
  }
  Status = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory, HIGH_BASE, HIGH_SIZE, EFI_MEMORY_WB);
  if (!EFI_ERROR (Status)) {
    gDS->SetMemorySpaceAttributes (HIGH_BASE, HIGH_SIZE, EFI_MEMORY_WB);
    PANEL_STATE->HighMb = (UINT32)(HIGH_SIZE >> 20);
  }
  DEBUG ((DEBUG_ERROR, "ares: high memory %Lx + %Lx %r\n", HIGH_BASE, HIGH_SIZE, Status));
}

EFI_STATUS EFIAPI
AresPlatformEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status;
  EFI_EVENT  Timer;
  EFI_HANDLE Handle = NULL;
  UINTN      Size = 0;

  if (!PanelProbe (&mPanel)) {
    DEBUG ((DEBUG_ERROR, "ares: LK display state not recognised\n"));
    return EFI_DEVICE_ERROR;
  }
  TimerSelfTest ();
  AddHighMemory ();
  // The OS keeps using the frame buffer after ExitBootServices.
  mShadow = AllocateReservedPages (EFI_SIZE_TO_PAGES (SHADOW_BYTES));
  if (mShadow == NULL) { return EFI_OUT_OF_RESOURCES; }
  ZeroMem (mShadow, SHADOW_BYTES);
  mMode.FrameBufferBase = (UINTN)mShadow;
  Status = FrameBufferBltConfigure (mShadow, &mInfo, NULL, &Size);
  if (Status != RETURN_BUFFER_TOO_SMALL) { return EFI_DEVICE_ERROR; }
  mBlt = AllocatePool (Size);
  if (mBlt == NULL) { return EFI_OUT_OF_RESOURCES; }
  Status = FrameBufferBltConfigure (mShadow, &mInfo, mBlt, &Size);
  if (EFI_ERROR (Status)) { return Status; }
  PANEL_STATE->GopLow  = (UINT32)(UINTN)mShadow;
  PANEL_STATE->GopHigh = (UINT32)((UINTN)mShadow >> 32);
  DEBUG ((DEBUG_ERROR, "ares: GOP frame buffer %p\n", mShadow));
  mTouch = TouchStart (VIEW_WIDTH, VIEW_HEIGHT);
  mPump = !EFI_ERROR (PumpStart (Image, &mPanel, mShadow, VIEW_WIDTH, VIEW_ROWS));
  mBeats = PANEL_STATE->PumpBeats - 1;
  Status = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, KeyWait, NULL, &mKeys.WaitForKey);
  if (EFI_ERROR (Status)) { return Status; }
  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Tick, NULL, &Timer);
  if (EFI_ERROR (Status)) { return Status; }
  Status = gBS->SetTimer (Timer, TimerPeriodic, TICK_100NS);
  if (EFI_ERROR (Status)) { return Status; }
  // Input shares the GOP handle, so connecting ConOut also connects the keys.
  return gBS->InstallMultipleProtocolInterfaces (&Handle,
                &gEfiDevicePathProtocolGuid, &mPath,
                &gEfiGraphicsOutputProtocolGuid, &mGop,
                &gEfiSimpleTextInProtocolGuid, &mKeys,
                &gEfiConsoleInDeviceGuid, NULL,
                &gEdkiiPlatformHasAcpiGuid, NULL, NULL);   // Releases AcpiTableDxe.
}
