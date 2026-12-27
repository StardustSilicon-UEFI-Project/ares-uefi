/** @file  Minimal UFSHCI model for the host test and QEMU. Never in a phone build.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_UFS_MODEL_H
#define ARES_UFS_MODEL_H
STATIC struct {
  UINT32 R[0x2400 / 4], Cg2, Cg3;
  UINT8  *Disk;
  UINT64 Blocks;
  UINT32 Attention, Writes, Commands;     // Pending unit attentions, bad commands.
  BOOLEAN Hang, Fatal, StuckRef;
} mM;

STATIC UINT32 ModelRd (UINT32 O) { return mM.R[O / 4]; }

STATIC VOID
ModelRun (VOID)
{
  UINT32 *T = (UINT32 *)(UINTN)(((UINT64)mM.R[0x54 / 4] << 32) | mM.R[0x50 / 4]);
  UINT8  *C = (UINT8 *)(UINTN)(((UINT64)T[5] << 32) | T[4]);
  UINT8  *P = C + (T[6] >> 16) * 4, *Src = NULL, Cap[8];
  UINT32 *D = (UINT32 *)(C + (T[7] >> 16) * 4), N = T[7] & 0xffff, I, J, Len, Want, Off = 0;
  UINT64 Lba, Cnt;
  mM.Commands++;
  Want = ((UINT32)C[12] << 24) | ((UINT32)C[13] << 16) | ((UINT32)C[14] << 8) | C[15];
  P[0] = 0x21; P[2] = C[2]; P[3] = C[3];
  T[2] = 0;
  if (mM.Attention) { mM.Attention--; P[7] = 2; P[36] = 6; return; }
  if (C[2] != 2) { P[7] = 2; P[36] = 5; return; }
  if (C[16] == 0x00) { return; }
  if (C[16] == 0x25) {
    Lba = mM.Blocks - 1;
    Cap[0] = (UINT8)(Lba >> 24); Cap[1] = (UINT8)(Lba >> 16); Cap[2] = (UINT8)(Lba >> 8); Cap[3] = (UINT8)Lba;
    Cap[4] = 0; Cap[5] = 0; Cap[6] = 0x10; Cap[7] = 0;
    Src = Cap;
  } else if (C[16] == 0x28) {
    Lba = ((UINT32)C[18] << 24) | ((UINT32)C[19] << 16) | ((UINT32)C[20] << 8) | C[21];
    Cnt = ((UINT32)C[23] << 8) | C[24];
    if (Lba + Cnt > mM.Blocks || Cnt * 4096 != Want) { P[7] = 2; P[36] = 5; return; }
    Src = mM.Disk + Lba * 4096;
  } else { mM.Writes++; P[7] = 2; P[36] = 5; return; }
  for (I = 0; I < N; I++) {
    UINT64 *To = (UINT64 *)(UINTN)(((UINT64)D[I * 4 + 1] << 32) | D[I * 4]);
    Len = (D[I * 4 + 3] & 0x3ffff) + 1;
    for (J = 0; J < Len / 8; J++) { To[J] = ((UINT64 *)(Src + Off))[J]; }
    Off += Len;
  }
  if (Off != Want) { T[2] = 5; }
}

STATIC VOID
ModelWr (UINT32 O, UINT32 V)
{
  if (O == 0x20) { mM.R[O / 4] &= ~V; return; }
  if (O == 0x5c) { mM.R[0x58 / 4] &= V; return; }
  mM.R[O / 4] = V;
  if (O == 0x144) { mM.R[O / 4] = (V & 1) && !mM.StuckRef ? 3 : V & 1; }
  if (O == 0x90 && V == 0x18) { mM.R[0x20 / 4] |= BIT10 | BIT5; mM.R[0x22c8 / 4] = 2U << 28; }
  if (O == 0x58 && (V & 1) && !mM.Hang) {
    // A stopped list or sleeping link executes nothing, as on hardware.
    if ((mM.R[0x60 / 4] & 1) == 0 || (mM.R[0x22c8 / 4] >> 28) == 3) { return; }
    ModelRun ();
    if (mM.Fatal) { mM.R[0x20 / 4] |= BIT16; }
    mM.R[0x58 / 4] = 0;
    mM.R[0x20 / 4] |= BIT0;
  }
}

STATIC UINT32 ModelCgRd (UINT32 O) { return O == 0xac ? mM.Cg2 : mM.Cg3; }
STATIC VOID ModelCgWr (UINT32 O, UINT32 V) { if (O == 0xa8) { mM.Cg2 &= ~V; } if (O == 0xc4) { mM.Cg3 &= ~V; } }

STATIC VOID
ModelReset (UINT8 *Disk, UINT64 Blocks)
{
  UINT32 I;
  for (I = 0; I < sizeof (mM.R) / 4; I++) { mM.R[I] = 0; }
  mM.R[0] = BIT24 | 31; mM.R[2] = 0x300; mM.R[0x30 / 4] = 0xf; mM.R[0x34 / 4] = 1;
  mM.R[0x144 / 4] = 3; mM.R[0x22c8 / 4] = 2U << 28;
  mM.Cg2 = 0; mM.Cg3 = 0; mM.Disk = Disk; mM.Blocks = Blocks;
  mM.Attention = 1; mM.Writes = 0; mM.Commands = 0;
  mM.Hang = FALSE; mM.Fatal = FALSE; mM.StuckRef = FALSE;
}
#endif
