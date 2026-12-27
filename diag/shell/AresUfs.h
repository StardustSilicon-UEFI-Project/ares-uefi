/** @file  Read-only UFSHCI path on the link LK left running. No reset, no link
    startup, no SCSI command other than TEST UNIT READY, READ CAPACITY, READ.
    The includer supplies UFS_RD/WR, CG_RD/WR, UFS_DELAY, UFS_CLEAN, UFS_INVAL,
    UFS_KICK and UFS_LOG, so the same code runs in the host test.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_UFS_H
#define ARES_UFS_H

#define UFS_LUN          2U          // sdc: the only LUN with Android partitions.
#define UFS_BLOCK        4096U
#define UFS_MAX_BLOCKS   256U        // 1 MiB per command.
#define UFS_DATA         0x1000U
#define UFS_DMA_BYTES    (UFS_DATA + UFS_MAX_BLOCKS * UFS_BLOCK)
#define UFS_UCD          0x800U
#define UFS_RESP         0x200U
#define UFS_PRDT         0x400U
#define UFS_PRD_BYTES    0x40000U

// infracfg_ao gates, a set status bit means the clock is off.
#define CG2_UFS          (BIT11 | BIT12 | BIT13 | BIT28 | BIT29 | BIT30)
#define CG3_UFS          BIT5

enum { UFS_OFF, UFS_E_CLOCK, UFS_E_HOST, UFS_E_BUSY, UFS_E_REFCLK, UFS_E_LINK,
       UFS_E_LIST, UFS_E_READY, UFS_E_CAPACITY, UFS_E_READ, UFS_E_TIMEOUT, UFS_UP = 0x10 };

typedef struct {
  UINT8   *Dma;                      // Contiguous, 4 KiB aligned, below 4 GiB.
  UINT64  Blocks;
  UINT32  Step, Detail;
  UINT8   Tag;
  BOOLEAN Listed;                    // Our request list is installed.
} ARES_UFS;

STATIC UINT32
UfsFail (ARES_UFS *U, UINT32 Step, UINT32 Detail)
{
  U->Step = Step;
  U->Detail = Detail;
  UFS_LOG ("ares ufs: stopped at step %x, detail %08x\n", Step, Detail);
  return Step;
}

STATIC BOOLEAN
UfsWait (UINT32 Reg, UINT32 Mask, UINT32 Want, UINT32 Us)
{
  UINT32 T;
  for (T = 0; (UFS_RD (Reg) & Mask) != Want; T += 10) {
    if (T >= Us) { return FALSE; }
    if (T % 100000 == 0) { UFS_KICK (); }
    UFS_DELAY (10);
  }
  return TRUE;
}

STATIC UINT32
UfsLink (VOID)
{
  UFS_WR (0x22c0, 0x20);             // MTK debug select, as Linux does.
  return UFS_RD (0x22c8) >> 28;      // 2 link up, 3 hibern8.
}

STATIC UINT32
Be32 (CONST UINT8 *P)
{
  return ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
}

// One read-direction command in slot 0. Detail: OCS, response, SCSI status, sense key.
STATIC UINT32
UfsCommand (ARES_UFS *U, CONST UINT8 *Cdb, UINT32 Bytes)
{
  UINT32 *Trd = (UINT32 *)U->Dma, *Prd = (UINT32 *)(U->Dma + UFS_UCD + UFS_PRDT);
  UINT8  *Cmd = U->Dma + UFS_UCD, *Rsp = Cmd + UFS_RESP, *Data = U->Dma + UFS_DATA;
  UINT64 A;
  UINT32 I, N, Is, Detail;

  if ((Cdb[0] != 0x00 && Cdb[0] != 0x25 && Cdb[0] != 0x28) ||
      Bytes > UFS_MAX_BLOCKS * UFS_BLOCK || (Bytes & 3) != 0) {
    return UfsFail (U, UFS_E_READ, 0xbad00000 | Cdb[0]);
  }
  for (I = 0; I < UFS_DATA / 4; I++) { Trd[I] = 0; }
  Cmd[0] = 0x01;
  Cmd[1] = Bytes ? 0x40 : 0;
  Cmd[2] = UFS_LUN;
  Cmd[3] = ++U->Tag;
  Cmd[12] = (UINT8)(Bytes >> 24); Cmd[13] = (UINT8)(Bytes >> 16);
  Cmd[14] = (UINT8)(Bytes >> 8);  Cmd[15] = (UINT8)Bytes;
  for (I = 0; I < 10; I++) { Cmd[16 + I] = Cdb[I]; }
  for (N = 0; N * UFS_PRD_BYTES < Bytes; N++) {
    A = (UINT64)(UINTN)Data + N * UFS_PRD_BYTES;
    I = Bytes - N * UFS_PRD_BYTES;
    Prd[N * 4] = (UINT32)A;
    Prd[N * 4 + 1] = (UINT32)(A >> 32);
    Prd[N * 4 + 3] = (I < UFS_PRD_BYTES ? I : UFS_PRD_BYTES) - 1;
  }
  A = (UINT64)(UINTN)Cmd;
  Trd[0] = (1U << 28) | ((Bytes ? 2U : 0U) << 25) | (1U << 24);
  Trd[2] = 0x0f;
  Trd[4] = (UINT32)A;
  Trd[5] = (UINT32)(A >> 32);
  Trd[6] = ((UFS_RESP / 4) << 16) | (UFS_RESP / 4);
  Trd[7] = ((UFS_PRDT / 4) << 16) | N;
  UFS_CLEAN (U->Dma, UFS_DATA + Bytes);

  UFS_WR (0x20, UFS_RD (0x20));
  UFS_WR (0x58, 1);
  if (!UfsWait (0x58, 1, 0, 5000000)) {
    Is = UFS_RD (0x20);
    UFS_WR (0x5c, ~1U);
    UfsWait (0x58, 1, 0, 1000000);
    UFS_WR (0x60, 0);
    U->Blocks = 0;                   // Never reuse the slot or its buffer.
    return UfsFail (U, UFS_E_TIMEOUT, Is);
  }
  Is = UFS_RD (0x20);
  UFS_WR (0x20, Is);
  UFS_INVAL (U->Dma, UFS_DATA + Bytes);
  Detail = ((Trd[2] & 0xff) << 24) | ((UINT32)Rsp[6] << 16) | ((UINT32)Rsp[7] << 8) | (Rsp[36] & 15);
  if ((Is & 0x70880) != 0) { return UfsFail (U, UFS_E_READ, Is); }
  if ((Trd[2] & 0xff) != 0 || (Rsp[0] & 0x3f) != 0x21 || Rsp[3] != U->Tag ||
      Rsp[6] != 0 || Rsp[7] != 0 || Be32 (Rsp + 12) != 0) {
    U->Detail = Detail;
    return UFS_E_READ;               // Caller decides: unit attention is normal once.
  }
  return 0;
}

STATIC UINT32
UfsRead (ARES_UFS *U, UINT64 Lba, UINT32 Count)
{
  UINT8  Cdb[10] = { 0x28 };
  UINT32 Try, Rc = UFS_E_READ;
  if (Count == 0 || Count > UFS_MAX_BLOCKS || Lba >= U->Blocks || Count > U->Blocks - Lba) {
    return UFS_E_READ;
  }
  Cdb[2] = (UINT8)(Lba >> 24); Cdb[3] = (UINT8)(Lba >> 16);
  Cdb[4] = (UINT8)(Lba >> 8);  Cdb[5] = (UINT8)Lba;
  Cdb[7] = (UINT8)(Count >> 8); Cdb[8] = (UINT8)Count;
  for (Try = 0; Try < 3 && Rc == UFS_E_READ; Try++) { Rc = UfsCommand (U, Cdb, Count * UFS_BLOCK); }
  if (Rc != 0) { return UfsFail (U, Rc, U->Detail); }
  return 0;
}

STATIC UINT32
UfsStart (ARES_UFS *U)
{
  STATIC CONST UINT8 Ready[10] = { 0x00 }, Capacity[10] = { 0x25 };
  UINT64 A = (UINT64)(UINTN)U->Dma;
  UINT32 V, Hcs, Try, Rc;

  // Reading a gated block can hang the bus, so the gates come first.
  if ((CG_RD (0xac) & CG2_UFS) != 0 || (CG_RD (0xc8) & CG3_UFS) != 0) {
    UFS_LOG ("ares ufs: gates %08x %08x, enabling\n", CG_RD (0xac), CG_RD (0xc8));
    CG_WR (0xa8, CG2_UFS);
    CG_WR (0xc4, CG3_UFS);
    UFS_DELAY (100);
    V = (CG_RD (0xac) & CG2_UFS) | (CG_RD (0xc8) & CG3_UFS);
    if (V != 0) { return UfsFail (U, UFS_E_CLOCK, V); }
  }
  Hcs = UFS_RD (0x30);
  UFS_LOG ("ares ufs: cap %08x ver %x hce %x hcs %x ahit %x\n",
    UFS_RD (0x00), UFS_RD (0x08), UFS_RD (0x34), Hcs, UFS_RD (0x18));
  UFS_LOG ("ares ufs: dbr %x %x list %08x run %x refclk %x link %x\n",
    UFS_RD (0x58), UFS_RD (0x78), UFS_RD (0x50), UFS_RD (0x60), UFS_RD (0x144), UfsLink ());
  // Device present and transfer list ready, otherwise LK shut the host down.
  if ((UFS_RD (0x34) & 1) == 0 || (Hcs & (BIT0 | BIT1)) != (BIT0 | BIT1)) {
    return UfsFail (U, UFS_E_HOST, (UFS_RD (0x34) << 16) | (Hcs & 0xffff));
  }
  if (UFS_RD (0x58) != 0 || UFS_RD (0x78) != 0) { return UfsFail (U, UFS_E_BUSY, UFS_RD (0x58)); }
  if ((A >> 32) != 0 || (A & 0xfff) != 0) {
#ifndef ARES_UFS_HOST
    return UfsFail (U, UFS_E_LIST, 0xadd);
#endif
  }

  UFS_WR (0x24, 0);                  // Polled only.
  UFS_WR (0x18, 0);                  // No auto-hibern8 while we own the link.
  if ((UFS_RD (0x144) & 3) != 3) {
    UFS_WR (0x144, 1);
    if (!UfsWait (0x144, 3, 3, 3000)) { return UfsFail (U, UFS_E_REFCLK, UFS_RD (0x144)); }
    UFS_DELAY (100);
  }
  if (UfsLink () == 3) {
    if ((UFS_RD (0x30) & BIT3) == 0) { return UfsFail (U, UFS_E_LINK, UFS_RD (0x30)); }
    UFS_WR (0x20, UFS_RD (0x20));
    UFS_WR (0x94, 0); UFS_WR (0x98, 0); UFS_WR (0x9c, 0);
    UFS_WR (0x90, 0x18);             // DME_HIBERNATE_EXIT
    if (!UfsWait (0x20, BIT10 | BIT5, BIT10 | BIT5, 500000)) {
      return UfsFail (U, UFS_E_LINK, 0x18000000 | UFS_RD (0x20));
    }
  }
  // Other values are logged only: the probe encoding is not documented for MT6893.

  UFS_WR (0x60, 0);
  UFS_WR (0x50, (UINT32)A);
  UFS_WR (0x54, (UINT32)(A >> 32));
  UFS_WR (0x60, 1);
  U->Listed = TRUE;
  if (UFS_RD (0x50) != (UINT32)A || UFS_RD (0x54) != (UINT32)(A >> 32) || (UFS_RD (0x60) & 1) == 0) {
    return UfsFail (U, UFS_E_LIST, UFS_RD (0x50));
  }
  for (Try = 0, Rc = UFS_E_READ; Try < 4 && Rc == UFS_E_READ; Try++) { Rc = UfsCommand (U, Ready, 0); }
  if (Rc != 0) { return UfsFail (U, Rc == UFS_E_READ ? UFS_E_READY : Rc, U->Detail); }
  Rc = UfsCommand (U, Capacity, 8);
  if (Rc != 0) { return UfsFail (U, Rc == UFS_E_READ ? UFS_E_CAPACITY : Rc, U->Detail); }
  V = Be32 (U->Dma + UFS_DATA);
  if (Be32 (U->Dma + UFS_DATA + 4) != UFS_BLOCK || V == 0xffffffff || V < 64) {
    return UfsFail (U, UFS_E_CAPACITY, Be32 (U->Dma + UFS_DATA + 4));
  }
  U->Blocks = (UINT64)V + 1;
  U->Step = UFS_UP;
  U->Detail = V;
  UFS_LOG ("ares ufs: LUN %d ready, %d MiB, read only\n", UFS_LUN, (UINT32)(U->Blocks >> 8));
  return 0;
}

STATIC VOID
UfsStop (ARES_UFS *U)
{
  if (U->Listed) { UFS_WR (0x60, 0); }
  U->Listed = FALSE;
  U->Blocks = 0;
}
#endif
