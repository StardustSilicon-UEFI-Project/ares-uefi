/** @file  ares identity map: checked DRAM window, FD, framebuffer and used MMIO.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiPei.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>

VOID
ArmVirtGetMemoryMap (
  OUT ARM_MEMORY_REGION_DESCRIPTOR  **Map
  )
{
  UINT64 Fd = PcdGet64 (PcdFdBaseAddress);
  UINT64 Fv = PcdGet64 (PcdFvBaseAddress);
  ARM_MEMORY_REGION_DESCRIPTOR Table[] = {
    { PcdGet64 (PcdSystemMemoryBase), PcdGet64 (PcdSystemMemoryBase),
      PcdGet64 (PcdSystemMemorySize), ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK },
    { Fd, Fd, Fv - Fd, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK },
    { Fv, Fv, FixedPcdGet32 (PcdFvSize), ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_RO },
    // The display engine is not coherent, so never cache its buffer.
    { 0x77620000, 0x77620000, 0x027e0000, ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED },
#ifdef ARES_SHELL_SIM
    { 0x08000000, 0x08000000, 0x02000000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE },
#else
    { 0x0c000000, 0x0c000000, 0x00240000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // GICv3
    { 0x10000000, 0x10000000, 0x00002000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // topckgen, infracfg_ao
    { 0x10005000, 0x10005000, 0x00001000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // GPIO
    { 0x1101d000, 0x1101d000, 0x00001000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // SPI6, touch
    { 0x11f00000, 0x11f00000, 0x00001000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // I2C5, MT6360
    { 0x11f02000, 0x11f02000, 0x00001000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // I2C5 clock gate
    { 0x11270000, 0x11270000, 0x00003000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // UFSHCI
    { 0x10006000, 0x10006000, 0x00002000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // SPM, WDT
    { 0x10010000, 0x10010000, 0x00001000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // keypad
    { 0x14000000, 0x14000000, 0x00002000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // OVL0, OVL0_2L
    { 0x1400e000, 0x1400e000, 0x00001000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // DSI0
    { 0x14116000, 0x14116000, 0x00002000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE }, // MMSYS, MUTEX
#endif
    { 0 }
  };

  *Map = AllocatePool (sizeof (Table));
  ASSERT (*Map != NULL);
  if (*Map != NULL) {
    CopyMem (*Map, Table, sizeof (Table));
  }
}
