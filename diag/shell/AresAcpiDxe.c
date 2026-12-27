/** @file  Minimal ares ACPI tables: FADT, MADT, GTDT and an almost empty DSDT.

  Only the boot CPU is listed. On a related MediaTek phone GenieZone drops the
  PSCI CPU_ON context_id that Windows needs, so secondary cores come later.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <IndustryStandard/Acpi65.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AcpiTable.h>

#define HEADER(Sig, Type, Rev)  { Sig, sizeof (Type), Rev, 0, \
  { 'S','T','D','U','S','T' }, SIGNATURE_64 ('A','R','E','S','6','8','9','3'), \
  1, SIGNATURE_32 ('S','T','D','S'), 1 }

#pragma pack (1)
typedef struct {
  EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER  Madt;
  EFI_ACPI_6_5_GIC_STRUCTURE                           Cpu;
  EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE               Dist;
  EFI_ACPI_6_5_GICR_STRUCTURE                          Redist;
} ARES_MADT;

// Scope (\_SB) { Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, Zero) }
//                Device (TCH0) { Name (_HID, "ARES0001") Name (_UID, Zero) } }
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER  Header;
  UINT8                        Aml[63];
} ARES_DSDT;
#pragma pack ()

STATIC ARES_DSDT mDsdt = {
  HEADER (EFI_ACPI_6_5_DIFFERENTIATED_SYSTEM_DESCRIPTION_TABLE_SIGNATURE, ARES_DSDT, 2),
  { 0x10, 0x3e, '\\', '_', 'S', 'B', '_',
    0x5b, 0x82, 0x1a, 'C', 'P', 'U', '0',
    0x08, '_', 'H', 'I', 'D', 0x0d, 'A', 'C', 'P', 'I', '0', '0', '0', '7', 0,
    0x08, '_', 'U', 'I', 'D', 0x00,
    0x5b, 0x82, 0x1a, 'T', 'C', 'H', '0',
    0x08, '_', 'H', 'I', 'D', 0x0d, 'A', 'R', 'E', 'S', '0', '0', '0', '1', 0,
    0x08, '_', 'U', 'I', 'D', 0x00 }
};

STATIC EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE mFadt = {
  .Header = HEADER (EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE,
                    EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE,
                    EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_REVISION),
  .PreferredPmProfile = EFI_ACPI_6_5_PM_PROFILE_TABLET,
  .Flags              = EFI_ACPI_6_5_WBINVD | EFI_ACPI_6_5_HW_REDUCED_ACPI,
  .ArmBootArch        = EFI_ACPI_6_5_ARM_PSCI_COMPLIANT,
  .MinorVersion       = EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_MINOR_REVISION
};

// Device tree: PPIs 13, 14, 11 and 10, level, active high.
STATIC EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE mGtdt = {
  .Header = HEADER (EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE_SIGNATURE,
                    EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE,
                    EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE_REVISION),
  .CntControlBasePhysicalAddress = MAX_UINT64,
  .SecurePL1TimerGSIV            = 29,
  .NonSecurePL1TimerGSIV         = 30,
  .VirtualTimerGSIV              = 27,
  .NonSecurePL2TimerGSIV         = 26,
  .CntReadBasePhysicalAddress    = MAX_UINT64
};

STATIC ARES_MADT mMadt = {
  .Madt.Header = HEADER (EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE, ARES_MADT,
                         EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION),
  .Cpu.Type    = 0x0b, .Cpu.Length = sizeof (EFI_ACPI_6_5_GIC_STRUCTURE),
  .Cpu.Flags   = EFI_ACPI_6_5_GIC_ENABLED,
  .Cpu.PerformanceInterruptGsiv = 23,
  .Dist.Type   = 0x0c, .Dist.Length = sizeof (EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE),
  .Dist.GicVersion = EFI_ACPI_6_5_GIC_V3,
  .Redist.Type = 0x0e, .Redist.Length = sizeof (EFI_ACPI_6_5_GICR_STRUCTURE),
  .Redist.DiscoveryRangeLength = 0x200000
};

EFI_STATUS EFIAPI
AresAcpiEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_ACPI_TABLE_PROTOCOL *Acpi;
  EFI_ACPI_DESCRIPTION_HEADER *Tables[] = {
    &mDsdt.Header, &mFadt.Header, &mMadt.Madt.Header, &mGtdt.Header
  };
  EFI_STATUS Status;
  UINT64     Mpidr;
  UINTN      I, Key;

  STATIC_ASSERT (sizeof (ARES_DSDT) == 99, "DSDT length");
  __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (Mpidr));
  mMadt.Cpu.MPIDR = Mpidr & 0xff00ffffffULL;
  mMadt.Dist.PhysicalBaseAddress = PcdGet64 (PcdGicDistributorBase);
  mMadt.Redist.DiscoveryRangeBaseAddress = PcdGet64 (PcdGicRedistributorsBase);
#ifdef ARES_SHELL_SIM
  // QEMU without EL2 takes PSCI calls through HVC; the phone uses SMC.
  UINT64 El;
  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
  if (((El >> 2) & 3) == 1) { mFadt.ArmBootArch |= EFI_ACPI_6_5_ARM_PSCI_USE_HVC; }
#endif

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  for (I = 0; !EFI_ERROR (Status) && I < ARRAY_SIZE (Tables); I++) {
    Status = Acpi->InstallAcpiTable (Acpi, Tables[I], Tables[I]->Length, &Key);
  }
  DEBUG ((DEBUG_ERROR, "ares ACPI: %u of %u tables, MPIDR %Lx GICD %Lx GICR %Lx %r\n",
    (UINT32)I, (UINT32)ARRAY_SIZE (Tables), mMadt.Cpu.MPIDR, mMadt.Dist.PhysicalBaseAddress,
    mMadt.Redist.DiscoveryRangeBaseAddress, Status));
  return Status;
}
