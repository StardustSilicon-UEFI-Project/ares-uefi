/** @file  Serves the live touch mailbox through GetVariable, so an unprivileged
    kernel is not needed in Windows: user mode reads it as a firmware variable.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "AresPanel.h"
#include "AresTouchBox.h"
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

STATIC EFI_GUID         mGuid = { 0x6d1f0a52, 0x93c4, 0x4e0b, { 0xb1, 0x7e, 0x53, 0x54, 0x41, 0x52, 0x44, 0x55 } };
STATIC CHAR16           mName[] = L"AresTouch";
STATIC EFI_GET_VARIABLE mGetVariable;
STATIC ARES_TOUCH_BOX   *mBox;

STATIC EFI_STATUS EFIAPI
TouchGetVariable (CHAR16 *Name, EFI_GUID *Guid, UINT32 *Attributes, UINTN *Size, VOID *Data)
{
  volatile ARES_TOUCH_BOX *Box = mBox;
  UINT32                  Seq, Try;
  if (Name == NULL || Guid == NULL || Size == NULL || !CompareGuid (Guid, &mGuid) || StrCmp (Name, mName) != 0) {
    return mGetVariable (Name, Guid, Attributes, Size, Data);
  }
  if (Attributes != NULL) { *Attributes = EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS; }
  if (*Size < sizeof (*mBox)) { *Size = sizeof (*mBox); return EFI_BUFFER_TOO_SMALL; }
  if (Data == NULL) { return EFI_INVALID_PARAMETER; }
  for (Try = 0; Try < 1000; Try++) {
    Seq = Box->Seq;
    MemoryFence ();
    if (Seq & 1) { continue; }
    CopyMem (Data, mBox, sizeof (*mBox));
    MemoryFence ();
    if (Box->Seq == Seq) { *Size = sizeof (*mBox); return EFI_SUCCESS; }
  }
  return EFI_DEVICE_ERROR;
}

STATIC VOID EFIAPI
AddressChange (EFI_EVENT Event, VOID *Context)
{
  EfiConvertPointer (0, (VOID **)&mBox);
  EfiConvertPointer (0, (VOID **)&mGetVariable);
}

EFI_STATUS EFIAPI
AresTouchEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_EVENT  Event;
  EFI_STATUS Status;
  EFI_TPL    Old;
  mBox = (ARES_TOUCH_BOX *)(UINTN)(PANEL_STATE->TouchLow | LShiftU64 (PANEL_STATE->TouchHigh, 32));
  if (mBox == NULL || mBox->Magic != ARES_TOUCH_MAGIC) { return EFI_NOT_FOUND; }
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, AddressChange, NULL,
                  &gEfiEventVirtualAddressChangeGuid, &Event);
  if (EFI_ERROR (Status)) { return Status; }
  Old = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  mGetVariable = gRT->GetVariable;
  gRT->GetVariable = TouchGetVariable;
  gRT->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 (gRT, gRT->Hdr.HeaderSize, &gRT->Hdr.CRC32);
  gBS->RestoreTPL (Old);
  DEBUG ((DEBUG_ERROR, "ares touch: step %x detail %x, mailbox %p\n", mBox->Step, mBox->Detail, mBox));
  return EFI_SUCCESS;
}
