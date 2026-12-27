/** @file  Read-only Block I/O for the ares user LUN; PartitionDxe does the GPT.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "AresPanel.h"
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/Cpu.h>
#include <Protocol/DevicePath.h>

#define UFS_DELAY(Us)     gBS->Stall (Us)
#define UFS_CLEAN(P, N)   WriteBackInvalidateDataCacheRange (P, N)
#define UFS_INVAL(P, N)   InvalidateDataCacheRange (P, N)
#define UFS_KICK()        PanelKickWatchdog ()
#define UFS_LOG(...)      DEBUG ((DEBUG_ERROR, __VA_ARGS__))
#ifdef ARES_SHELL_SIM
#define SIM_DISK          0x1c0000000ULL
#include "AresUfsModel.h"
#define UFS_RD(O)         ModelRd (O)
#define UFS_WR(O, V)      ModelWr (O, V)
#define CG_RD(O)          ModelCgRd (O)
#define CG_WR(O, V)       ModelCgWr (O, V)
#else
#define UFS_RD(O)         MmioRead32 (0x11270000 + (O))
#define UFS_WR(O, V)      MmioWrite32 (0x11270000 + (O), V)
#define CG_RD(O)          MmioRead32 (0x10001000 + (O))
#define CG_WR(O, V)       MmioWrite32 (0x10001000 + (O), V)
#endif
#include "AresUfs.h"

#pragma pack(1)
STATIC struct {
  VENDOR_DEVICE_PATH        Vendor;
  UFS_DEVICE_PATH           Ufs;
  EFI_DEVICE_PATH_PROTOCOL  End;
} mPath = {
  { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x8d0f6a1c, 0x2b7e, 0x4f35, { 0x91, 0x4a, 0x70, 0xc3, 0x5e, 0x12, 0xb8, 0x6d } } },
  { { MESSAGING_DEVICE_PATH, MSG_UFS_DP, { sizeof (UFS_DEVICE_PATH), 0 } }, 0, UFS_LUN },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};
#pragma pack()

STATIC ARES_UFS            mUfs;
STATIC EFI_BLOCK_IO_MEDIA  mMedia;

STATIC VOID
Report (VOID)
{
  PANEL_STATE->UfsStep = mUfs.Step;
  PANEL_STATE->UfsDetail = mUfs.Detail;
}

STATIC EFI_STATUS EFIAPI
Reset (EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended)
{
  return mUfs.Blocks != 0 ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC EFI_STATUS EFIAPI
ReadBlocks (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Size, VOID *Buffer)
{
  EFI_TPL Old;
  UINT32  Count, Rc = 0;
  UINT64  Blocks = Size / UFS_BLOCK;
  if (MediaId != mMedia.MediaId) { return EFI_MEDIA_CHANGED; }
  if (Size == 0) { return EFI_SUCCESS; }
  if (Buffer == NULL) { return EFI_INVALID_PARAMETER; }
  if (Size % UFS_BLOCK != 0) { return EFI_BAD_BUFFER_SIZE; }
  if (Lba > mMedia.LastBlock || Blocks > mMedia.LastBlock - Lba + 1) { return EFI_INVALID_PARAMETER; }
  while (Blocks != 0) {
    Count = (UINT32)MIN (Blocks, UFS_MAX_BLOCKS);
    // Per chunk, so the refresh and watchdog tick runs in between.
    Old = gBS->RaiseTPL (TPL_CALLBACK);
    Rc = UfsRead (&mUfs, Lba, Count);
    if (Rc == 0) { CopyMem (Buffer, mUfs.Dma + UFS_DATA, Count * UFS_BLOCK); }
    gBS->RestoreTPL (Old);
    if (Rc != 0) { Report (); return EFI_DEVICE_ERROR; }
    Lba += Count;
    Blocks -= Count;
    Buffer = (UINT8 *)Buffer + Count * UFS_BLOCK;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
WriteBlocks (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Size, VOID *Buffer)
{
  return EFI_WRITE_PROTECTED;
}

STATIC EFI_STATUS EFIAPI
FlushBlocks (EFI_BLOCK_IO_PROTOCOL *This)
{
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL mBlock = {
  EFI_BLOCK_IO_PROTOCOL_REVISION, &mMedia, Reset, ReadBlocks, WriteBlocks, FlushBlocks
};

// The next owner must not find our list still running in reclaimed memory.
STATIC VOID EFIAPI
Quiesce (EFI_EVENT Event, VOID *Context)
{
  UfsStop (&mUfs);
}

EFI_STATUS EFIAPI
AresUfsEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS            Status;
  EFI_EVENT             Event;
  EFI_HANDLE            Handle = NULL;
  EFI_PHYSICAL_ADDRESS  Dma = MAX_UINT32;
#ifdef ARES_SHELL_SIM
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  if (PANEL_STATE->HighMb == 0) { return EFI_NOT_FOUND; }
  Status = gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&Cpu);
  if (EFI_ERROR (Status)) { return Status; }
  Cpu->SetMemoryAttributes (Cpu, SIM_DISK, SIZE_1GB, EFI_MEMORY_WB);
  Cpu->SetMemoryAttributes (Cpu, SIM_DISK + SIZE_1GB - SIZE_2MB, SIZE_4MB, EFI_MEMORY_WB);
  ModelReset ((UINT8 *)(UINTN)SIM_DISK, *(UINT64 *)(UINTN)(SIM_DISK + UFS_BLOCK + 32) + 1);
#endif
  // Reserved: a timed-out command could still write here after we give up.
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (UFS_DMA_BYTES), &Dma);
  if (EFI_ERROR (Status)) { return Status; }
  mUfs.Dma = (UINT8 *)(UINTN)Dma;
  if (UfsStart (&mUfs) != 0) {
    UfsStop (&mUfs);
    Report ();
    return EFI_DEVICE_ERROR;
  }
  Report ();
  mMedia.MediaId = 1;
  mMedia.MediaPresent = TRUE;
  mMedia.ReadOnly = TRUE;
  mMedia.BlockSize = UFS_BLOCK;
  mMedia.IoAlign = 8;
  mMedia.LastBlock = mUfs.Blocks - 1;
  Status = gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, Quiesce, NULL, &Event);
  if (EFI_ERROR (Status)) { UfsStop (&mUfs); return Status; }
  return gBS->InstallMultipleProtocolInterfaces (&Handle,
                &gEfiDevicePathProtocolGuid, &mPath,
                &gEfiBlockIoProtocolGuid, &mBlock, NULL);
}
