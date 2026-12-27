/** @file  Ares P0.2: validate the handoff and select an early, FD-only stack.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Include/libfdt.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrePiLib.h>
#include "AresDiag.h"

#define ARES_DXE_BASE  0x60000000ULL
#define ARES_DXE_SIZE  0x0e000000ULL
// Must match AresPlatformDxe.c; flag is PANEL_SHARED.HighFree.
#define ARES_HIGH_BASE 0x140000000ULL
#define ARES_HIGH_SIZE 0x100000000ULL
#define ARES_HIGH_FLAG 0x320

VOID
AresSignal (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *Trace);

STATIC BOOLEAN
Reject (volatile ARES_TRACE *Trace, UINT64 Reason)
{
  Trace->Reason = Reason;
  return FALSE;
}

// The bundled fdt_check_header checks magic/version only. Accept canonical
// v17 order, verify the declared slices BEFORE traversal and never pack in
// place: a loader can hand us read-only input with a large unused tail.
STATIC BOOLEAN
CopyTree (UINT8 *Fd, CONST UINT8 *Source, volatile ARES_TRACE *Trace)
{
  UINT32 Total, Map, Tree, TreeLen, Strings, StrLen, Used;
  UINT8 *Dt = Fd + 64;
  CONST UINT8 *P;
  INT32 Offset, Next, Depth;
  UINT32 Tag;

  if (((UINTN)Source < 0x40000000) || ((UINTN)Source > MAX_UINTN - SIZE_2MB) ||
      (((UINTN)Source >= (UINTN)Fd) && ((UINTN)Source < (UINTN)Fd + ARES_FD_LENGTH))) {
    return Reject (Trace, WHY_POINTER);
  }
  if ((fdt_check_header (Source) != 0) || (fdt_magic (Source) != FDT_MAGIC) ||
      (fdt_version (Source) != 17)) {
    return Reject (Trace, WHY_HEADER);
  }
  Total = fdt_totalsize (Source);
  Trace->Total = Total;
  Map = fdt_off_mem_rsvmap (Source);
  Tree = fdt_off_dt_struct (Source);
  TreeLen = fdt_size_dt_struct (Source);
  Strings = fdt_off_dt_strings (Source);
  StrLen = fdt_size_dt_strings (Source);
  if ((Total > SIZE_2MB) || (Total < sizeof (struct fdt_header)) ||
      (Strings > Total) || (StrLen == 0) || (StrLen > Total - Strings) ||
      (Tree > Strings) || (TreeLen < 16) || (TreeLen > Strings - Tree) ||
      (((Tree | TreeLen) & 3) != 0) || ((Map & 7) != 0) ||
      (Map < sizeof (struct fdt_header)) || (Map > Tree) || (Tree - Map < 16)) {
    return Reject (Trace, WHY_LENGTH);
  }
  Used = Strings + StrLen;
  if ((Used > ARES_TRACE_OFFSET - 64) ||
      (((UINTN)Source < (UINTN)Fd) && ((UINTN)Source + Used > (UINTN)Fd))) {
    return Reject (Trace, WHY_LENGTH);
  }
  CopyMem (Dt, Source, Used);
  fdt_set_totalsize (Dt, Used);
  Trace->Copied = Used;
  if (Dt[Used - 1] != 0) {
    return Reject (Trace, WHY_STRUCTURE);
  }
  for (; Map <= Tree - 16; Map += 16) {
    if (IsZeroBuffer (Dt + Map, 16)) {
      break;
    }
  }
  if (Map > Tree - 16) {
    return Reject (Trace, WHY_STRUCTURE);
  }
  Depth = 0;
  for (Offset = 0; (UINT32)Offset < TreeLen; Offset = Next) {
    Tag = fdt_next_tag (Dt, Offset, &Next);
    if ((Next <= Offset) || ((UINT32)Next > TreeLen) ||
        ((Offset == 0) && (Tag != FDT_BEGIN_NODE))) {
      return Reject (Trace, WHY_STRUCTURE);
    }
    switch (Tag) {
    case FDT_BEGIN_NODE:
      if (((Depth == 0) && (Offset != 0)) || (++Depth > 128)) {
        return Reject (Trace, WHY_STRUCTURE);
      }
      break;
    case FDT_PROP:
      P = Dt + Tree + Offset;
      if ((Depth == 0) || (Next - Offset < 12) ||
          (fdt32_to_cpu (*(CONST fdt32_t *)(P + 4)) > (UINT32)(Next - Offset - 12)) ||
          (fdt32_to_cpu (*(CONST fdt32_t *)(P + 8)) >= StrLen)) {
        return Reject (Trace, WHY_STRUCTURE);
      }
      break;
    case FDT_END_NODE:
      if (--Depth < 0) {
        return Reject (Trace, WHY_STRUCTURE);
      }
      break;
    case FDT_NOP:
      break;
    case FDT_END:
      if ((Depth == 0) && ((UINT32)Next == TreeLen)) {
        return TRUE;
      }
      return Reject (Trace, WHY_STRUCTURE);
    default:
      return Reject (Trace, WHY_STRUCTURE);
    }
  }
  return Reject (Trace, WHY_STRUCTURE);
}

STATIC BOOLEAN
ReadMemory (CONST VOID *Dt, UINT64 *Base, UINT64 *Size, UINTN Fd)
{
  INT32 Node, Len;
  CONST fdt32_t *Reg;

  // Both the captured ares DT and QEMU virt use two address and two size cells.
  Reg = fdt_getprop (Dt, 0, "#address-cells", &Len);
  if ((Reg == NULL) || (Len != 4) || (fdt32_to_cpu (Reg[0]) != 2)) {
    return FALSE;
  }
  Reg = fdt_getprop (Dt, 0, "#size-cells", &Len);
  if ((Reg == NULL) || (Len != 4) || (fdt32_to_cpu (Reg[0]) != 2)) {
    return FALSE;
  }
  Node = fdt_path_offset (Dt, "/memory");
  if (Node <= 0) {
    return FALSE;
  }
  Reg = fdt_getprop (Dt, Node, "reg", &Len);
  if ((Reg == NULL) || (Len < 16) || ((Len & 15) != 0)) {
    return FALSE;
  }
  *Base = ((UINT64)fdt32_to_cpu (Reg[0]) << 32) | fdt32_to_cpu (Reg[1]);
  *Size = ((UINT64)fdt32_to_cpu (Reg[2]) << 32) | fdt32_to_cpu (Reg[3]);
  return (*Base <= Fd) && (*Size >= ARES_FD_LENGTH) && (*Size <= MAX_UINT64 - *Base) &&
         (Fd - *Base <= *Size - ARES_FD_LENGTH);
}

STATIC BOOLEAN
IsAres (CONST VOID *Dt, INT32 Chosen)
{
  STATIC CONST CHAR8 Key[] = "androidboot.product.hardware.sku=";
  INT32 Start, Pos, Len;
  CONST CHAR8 *Args;
  BOOLEAN Found = FALSE;

  if (Chosen < 0) {
    return FALSE;
  }
  Args = fdt_getprop (Dt, Chosen, "bootargs", &Len);
  if ((Args == NULL) || (Len <= 0) || (Args[Len - 1] != 0)) {
    return FALSE;
  }
  for (Start = 0, Pos = 0; Pos < Len; ++Pos) {
    if ((Args[Pos] == 0) && (Pos != Len - 1)) {
      return FALSE;
    }
    if ((Args[Pos] != ' ') && (Args[Pos] != '\t') && (Args[Pos] != 0)) {
      continue;
    }
    if (((UINTN)(Pos - Start) >= sizeof (Key) - 1) &&
        (CompareMem (Args + Start, Key, sizeof (Key) - 1) == 0)) {
      if (Found || ((UINTN)(Pos - Start) != sizeof (Key) - 1 + 4) ||
          (CompareMem (Args + Pos - 4, "ares", 4) != 0)) {
        return FALSE;
      }
      Found = TRUE;
    }
    Start = Pos + 1;
  }
  return Found;
}

STATIC BOOLEAN
MakeHob (UINT8 *Fd, volatile ARES_TRACE *Trace)
{
  EFI_HOB_HANDOFF_INFO_TABLE *Hob;
  EFI_HOB_GENERIC_HEADER *End;
  UINT8 *Bottom = Fd + ARES_HOB_OFFSET;
  UINT8 *Top = Fd + ARES_HOB_LIMIT;
  Trace->Stage = ST_HOB;
  Hob = HobConstructor (Bottom, Top - Bottom, Bottom, Top);
  Trace->Hob = (UINTN)Hob;
  if ((VOID *)Hob != Bottom) {
    return FALSE;
  }
  End = (EFI_HOB_GENERIC_HEADER *)(Hob + 1);
  if ((Hob->Header.HobType != EFI_HOB_TYPE_HANDOFF) || (Hob->Header.HobLength != sizeof (*Hob)) ||
      (Hob->Version != EFI_HOB_HANDOFF_TABLE_VERSION) || (Hob->EfiMemoryBottom != (UINTN)Bottom) ||
      (Hob->EfiMemoryTop != (UINTN)Top) || (Hob->EfiFreeMemoryTop != (UINTN)Top) ||
      (Hob->EfiFreeMemoryBottom != (UINTN)(End + 1)) || (Hob->EfiEndOfHobList != (UINTN)End) ||
      (End->HobType != EFI_HOB_TYPE_END_OF_HOB_LIST) || (End->HobLength != sizeof (*End))) {
    return FALSE;
  }
  Trace->HobOk = ARES_HOB_MAGIC;
  return TRUE;
}

#ifdef ARES_SHELL
STATIC BOOLEAN
Outside (UINT64 Base, UINT64 Size, UINT64 Low, UINT64 Bytes)
{
  return (Size <= MAX_UINT64 - Base) && ((Base >= Low + Bytes) || (Base + Size <= Low));
}

// Recheck the window against this boot's tree. Unknown layouts fail closed.
STATIC BOOLEAN
WindowFree (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *Trace, UINT64 Base, UINT64 Size,
            UINT64 Low, UINT64 Want)
{
  INT32 Node, Parent, Len, I;
  UINT64 Addr, Bytes;
  CONST fdt32_t *Reg;

  if ((Base > Low) || (Size < Low + Want - Base) ||
      !Outside (Trace->Original, Trace->Total, Low, Want)) {
    return FALSE;
  }
  Reg = fdt_getprop (Dt, Chosen, "linux,initrd-end", &Len);
  if ((Reg == NULL) || ((Len != 4) && ((Len != 8) || (Reg[0] != 0))) ||
      (fdt32_to_cpu (Reg[Len / 4 - 1]) > Low)) {
    return FALSE;
  }
  for (I = 0; I < fdt_num_mem_rsv (Dt); I++) {
    if ((fdt_get_mem_rsv (Dt, I, &Addr, &Bytes) != 0) || !Outside (Addr, Bytes, Low, Want)) {
      return FALSE;
    }
  }
  Parent = fdt_path_offset (Dt, "/reserved-memory");
  if ((Parent < 0) || (Trace->RegCount == 0)) {
    return FALSE;
  }
  fdt_for_each_subnode (Node, Dt, Parent) {
    Reg = fdt_getprop (Dt, Node, "reg", &Len);
    if (Reg == NULL) {
      continue;  // Placed by Linux later, not owned at handoff.
    }
    if ((Len < 16) || ((Len & 15) != 0)) {
      return FALSE;
    }
    for (I = 0; I < Len / 4; I += 4) {
      Addr  = ((UINT64)fdt32_to_cpu (Reg[I]) << 32) | fdt32_to_cpu (Reg[I + 1]);
      Bytes = ((UINT64)fdt32_to_cpu (Reg[I + 2]) << 32) | fdt32_to_cpu (Reg[I + 3]);
      if (!Outside (Addr, Bytes, Low, Want)) {
        return FALSE;
      }
    }
  }
  return TRUE;
}
#endif

// FALSE returns to WFE in AresEntry.S. Only the shell profile lets ares into
// DXE, and then only with the checked window as its entire system memory.
BOOLEAN
AresDispatch (UINT8 *Fd, CONST UINT8 *Source, UINT64 *Base, UINT64 *Size)
{
  volatile ARES_TRACE *Trace = (volatile ARES_TRACE *)(Fd + ARES_TRACE_OFFSET);
  CONST VOID *Dt = Fd + 64;
  INT32 Node, Parent, Len, Chosen;
  CONST VOID *Root;
  BOOLEAN Safe;

  Trace->Stage = ST_CHECKING_DT;
  if (!CopyTree (Fd, Source, Trace)) {
    return FALSE;
  }
  Trace->Stage = ST_DT_COPIED;
  if (!ReadMemory (Dt, Base, Size, (UINTN)Fd)) {
    return Reject (Trace, WHY_MEMORY);
  }
  Root = fdt_getprop (Dt, 0, "compatible", &Len);
  if ((Root != NULL) && (Len == sizeof ("linux,dummy-virt")) &&
      (CompareMem (Root, "linux,dummy-virt", sizeof ("linux,dummy-virt")) == 0) &&
      (*Base == 0x40000000) && (*Size >= SIZE_128MB)) {
    Trace->Stage = ST_VIRT;
#ifdef ARES_SHELL_SIM
    // Same window as the phone; needs QEMU -m 2048 or more.
    if (*Size < SIZE_2GB) { return Reject (Trace, WHY_MEMORY); }
    *(volatile UINT32 *)((UINTN)Trace + ARES_HIGH_FLAG) = (*Size >= 7ULL * SIZE_1GB);
    *Base = ARES_DXE_BASE;
    *Size = ARES_DXE_SIZE;
#endif
    return TRUE;
  }
  if ((Root == NULL) || (Len != sizeof ("mediatek,MT6893")) ||
      (CompareMem (Root, "mediatek,MT6893", sizeof ("mediatek,MT6893")) != 0)) {
    return Reject (Trace, WHY_COMPATIBLE);
  }
  Trace->Stage = ST_BOARD;
  Parent = fdt_path_offset (Dt, "/reserved-memory");
  if (Parent >= 0) {
    fdt_for_each_subnode (Node, Dt, Parent) {
      if ((fdt_getprop (Dt, Node, "reg", &Len) != NULL) && (Len == 16)) {
        Trace->RegCount++;
      }
    }
  }
  Chosen = fdt_path_offset (Dt, "/chosen");
  // No peripheral access without matching boot-time board data, physical
  // placement and caches off, even for another MT6893 such as agate.
  Safe = ((UINTN)Fd == 0x40080000) && (*Base == 0x40000000) &&
         ((Trace->Sctlr & (BIT0 | BIT2)) == 0) && IsAres (Dt, Chosen);
  if (Safe) {
    AresScreenArm (Dt, Chosen, Trace);
  }
  if (!MakeHob (Fd, Trace)) {
    Trace->Reason = WHY_HOB;
    AresScreenShow (Trace);
    return FALSE;
  }
  if (!Safe) {
    return Reject (Trace, WHY_GUARD);
  }
  AresSignal (Dt, Chosen, Trace);
#ifdef ARES_SHELL
  if ((Trace->Reason == WHY_OK) && WindowFree (Dt, Chosen, Trace, *Base, *Size, ARES_DXE_BASE, ARES_DXE_SIZE)) {
    // Optional: without it the shell still runs in the low window.
    *(volatile UINT32 *)((UINTN)Trace + ARES_HIGH_FLAG) =
      WindowFree (Dt, Chosen, Trace, *Base, *Size, ARES_HIGH_BASE, ARES_HIGH_SIZE);
    // Keep the early fault screen installed until CpuDxe replaces it:
    // AresEntry.S restores VBAR from this slot.
    UINT64 Vbar;
    if (Trace->El == 2) {
      __asm__ volatile ("mrs %0, vbar_el2" : "=r" (Vbar));
    } else {
      __asm__ volatile ("mrs %0, vbar_el1" : "=r" (Vbar));
    }
    *(volatile UINT64 *)((UINTN)Trace + 0x98) = Vbar;
    *Base = ARES_DXE_BASE;
    *Size = ARES_DXE_SIZE;
    return TRUE;
  }
#endif
  if (Trace->Reason != WHY_OK
#ifdef ARES_DISPLAY_TIMING
      && Trace->Kicks == 0  // Do not attempt a second frame after a timing failure.
#endif
      ) {
    AresScreenShow (Trace);
  }
  return FALSE;
}
