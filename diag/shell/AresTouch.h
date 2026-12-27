/** @file  FT3658U on SPI6, powered by MT6360 LDO5 on I2C5. Polled, FIFO only.
    The includer supplies T_RD32/T_WR32/T_RD16/T_WR16/T_RD8/T_WR8 (physical
    address), T_US and T_LOG, so the same code runs in the host test.
    TouchPower runs once on the boot core, TouchPoll on the spare core.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_TOUCH_H
#define ARES_TOUCH_H

#define T_TOPCK      0x10000000U
#define T_INFRA      0x10001000U
#define T_GPIO       0x10005000U
#define T_SPI        0x1101d000U
#define T_I2C        0x11f00000U
#define T_I2C_CG     0x11f02000U

#define T_LDO_ADDR   0x64U
#define T_FIFO       32U
#define T_POINTS     3U                       // Registers 0x01..0x16 in one FIFO.
#define T_REPORT     22U
#define T_MAX_X      17280U
#define T_MAX_Y      38400U

enum { TOUCH_OFF, TOUCH_E_PINS, TOUCH_E_I2C, TOUCH_E_LDO, TOUCH_E_SPI,
       TOUCH_E_STATUS, TOUCH_E_CRC, TOUCH_E_ID, TOUCH_UP = 0x10 };

typedef struct {
  UINT32  Count;
  struct { UINT32 Id, X, Y; } Point[T_POINTS];   // Chip units, portrait.
} TOUCH_REPORT;

STATIC UINT8
TouchCrc8 (CONST UINT8 *P, UINT32 Len)
{
  UINT32 C = 0, I;
  while (Len--) {
    C ^= *P++;
    for (I = 0; I < 8; I++) { C = (C & 0x80) ? ((C << 1) ^ 0x07) & 0xff : C << 1; }
  }
  return (UINT8)C;
}

STATIC UINT16
TouchCrc16 (CONST UINT8 *P, UINT32 Len)
{
  UINT32 C = 0xffff, I;
  while (Len--) {
    C ^= *P++;
    for (I = 0; I < 8; I++) { C = (C & 1) ? (C >> 1) ^ 0x8408 : C >> 1; }
  }
  return (UINT16)C;
}

// One I2C5 message: write Out, then read In after a repeated start if InLen.
STATIC BOOLEAN
TouchI2c (CONST UINT8 *Out, UINT32 OutLen, UINT8 *In, UINT32 InLen)
{
  UINT32 I, Stat = 0;
  T_WR16 (T_I2C + 0x08, 0);                    // Polled: mask every interrupt.
  T_WR16 (T_I2C + 0x50, 1);                    // Soft reset.
  T_US (5);
  // 100 kHz at the fastest parent (136.5 MHz / 5), slower on any other parent.
  T_WR16 (T_I2C + 0x4c, 396);
  T_WR16 (T_I2C + 0x48, (4 << 8) | 4);
  T_WR16 (T_I2C + 0x10, BIT5 | BIT3 | (InLen ? (BIT4 | BIT1) : 0));
  T_WR16 (T_I2C + 0x28, 0x8001);
  T_WR16 (T_I2C + 0x1c, 0x000a);
  T_WR16 (T_I2C + 0x34, 0x0003);
  T_WR16 (T_I2C + 0x20, (2 << 8) | 45 | 1);
  T_WR16 (T_I2C + 0x2c, (2 << 6) | 45);
  T_WR16 (T_I2C + 0x30, 0);
  T_WR16 (T_I2C + 0x04, T_LDO_ADDR << 1);
  T_WR16 (T_I2C + 0x0c, 0x1ff);
  T_WR16 (T_I2C + 0x38, 1);
  T_WR16 (T_I2C + 0x14, OutLen);
  T_WR16 (T_I2C + 0x44, InLen);
  T_WR16 (T_I2C + 0x18, InLen ? 2 : 1);
  for (I = 0; I < OutLen; I++) { T_WR8 (T_I2C, Out[I]); }
  T_WR16 (T_I2C + 0x40, 1);
  T_WR16 (T_I2C + 0x24, 1);
  for (I = 0; I < 2000; I++) {
    Stat = T_RD16 (T_I2C + 0x0c);
    if (Stat & 0x12f) { break; }
    T_US (10);
  }
  T_WR16 (T_I2C + 0x0c, Stat);
  if ((Stat & 0x12e) != 0 || (Stat & 1) == 0) {
    T_WR16 (T_I2C + 0x50, 1);
    T_LOG ("ares touch: I2C status %x\n", Stat);
    return FALSE;
  }
  for (I = 0; I < InLen; I++) { In[I] = T_RD8 (T_I2C); }
  return TRUE;
}

STATIC BOOLEAN
TouchLdoRead (UINT8 Reg, UINT8 *Value)
{
  UINT8 Crc[3], In[2];
  if (!TouchI2c (&Reg, 1, In, 2)) { return FALSE; }
  Crc[0] = (T_LDO_ADDR << 1) | 1;
  Crc[1] = Reg;
  Crc[2] = In[0];
  *Value = In[0];
  return TouchCrc8 (Crc, 3) == In[1];
}

// Reads back, so a wrong voltage can never be followed by the enable.
STATIC BOOLEAN
TouchLdoUpdate (UINT8 Reg, UINT8 Mask, UINT8 Bits)
{
  UINT8 Old, New, Buf[5];
  // Only these LDO5 registers may ever be written.
  if (Reg != 0x0b && Reg != 0x0c && Reg != 0x0f) { return FALSE; }
  if (!TouchLdoRead (Reg, &Old)) { return FALSE; }
  New = (UINT8)((Old & ~Mask) | (Bits & Mask));
  if (New == Old) { return TRUE; }
  Buf[0] = T_LDO_ADDR << 1;
  Buf[1] = Reg;
  Buf[2] = New;
  Buf[3] = TouchCrc8 (Buf, 3);
  Buf[4] = 0;
  return TouchI2c (Buf + 1, 4, NULL, 0) && TouchLdoRead (Reg, &Old) &&
         ((Old ^ Bits) & Mask) == 0;
}

STATIC VOID
TouchPin (UINT32 Pin, BOOLEAN High)
{
  T_WR32 (T_GPIO + 0x100 + Pin / 32 * 16 + (High ? 4 : 8), 1U << (Pin % 32));
}

STATIC VOID
TouchPinMode (UINT32 Pin, UINT32 Mode)
{
  UINT32 Reg = T_GPIO + 0x300 + Pin / 8 * 16, Shift = Pin % 8 * 4;
  T_WR32 (Reg, (T_RD32 (Reg) & ~(15U << Shift)) | (Mode << Shift));
}

// Full duplex, chip select held for the whole frame.
STATIC BOOLEAN
TouchSpi (CONST UINT8 *Tx, UINT8 *Rx, UINT32 Len)
{
  UINT32 I, J, W, Cmd;
  if (Len == 0 || Len > T_FIFO) { return FALSE; }
  Cmd = T_RD32 (T_SPI + 0x18) & ~(BIT0 | BIT1 | BIT2);
  T_WR32 (T_SPI + 0x18, Cmd | BIT2);
  T_WR32 (T_SPI + 0x18, Cmd);
  (VOID)T_RD32 (T_SPI + 0x1c);                 // Reading clears a stale status.
  // 5 MHz at a 208 MHz parent, slower on any other parent.
  T_WR32 (T_SPI + 0x00, (41U << 16) | 41);
  T_WR32 (T_SPI + 0x28, (20U << 16) | 20);
  T_WR32 (T_SPI + 0x04, ((Len - 1) << 16) | 41);
  T_WR32 (T_SPI + 0x24, 0);
  // Mode 0, MSB first, FIFO.
  Cmd = BIT12 | BIT13 | BIT16 | BIT17;
  T_WR32 (T_SPI + 0x18, Cmd);
  for (I = 0; I < Len; I += 4) {
    for (W = 0, J = 0; J < 4 && I + J < Len; J++) { W |= (UINT32)Tx[I + J] << (8 * J); }
    T_WR32 (T_SPI + 0x10, W);
  }
  T_WR32 (T_SPI + 0x18, Cmd | BIT0);
  for (I = 0; (T_RD32 (T_SPI + 0x1c) & 3) == 0; I++) {
    if (I == 1000) { return FALSE; }
    T_US (5);
  }
  for (I = 0; I < Len; I += 4) {
    W = T_RD32 (T_SPI + 0x14);
    for (J = 0; J < 4 && I + J < Len; J++) { Rx[I + J] = (UINT8)(W >> (8 * J)); }
  }
  return TRUE;
}

STATIC UINT32
TouchRead (UINT8 Reg, UINT8 *Data, UINT32 Len)
{
  UINT8  Tx[T_FIFO], Rx[T_FIFO];
  UINT32 I;
  UINT16 Crc;
  if (Len + 9 > T_FIFO) { return TOUCH_E_SPI; }
  for (I = 0; I < T_FIFO; I++) { Tx[I] = 0; Rx[I] = 0; }
  Tx[0] = Reg;
  Tx[1] = 0xa0;
  Tx[3] = (UINT8)Len;
  if (!TouchSpi (Tx, Rx, Len + 9)) { return TOUCH_E_SPI; }
  if (Rx[3] & 0xa0) { return TOUCH_E_STATUS; }
  Crc = TouchCrc16 (Rx + 7, Len);
  if (Rx[7 + Len] != (Crc & 0xff) || Rx[8 + Len] != Crc >> 8) { return TOUCH_E_CRC; }
  for (I = 0; I < Len; I++) { Data[I] = Rx[7 + I]; }
  return TOUCH_UP;
}

// Detail: last register value or chip id read.
STATIC UINT32
TouchPower (UINT32 *Detail)
{
  UINT8  A = 0, B = 0;
  UINT32 I, R = TOUCH_E_SPI;

  *Detail = T_RD32 (T_GPIO + 0x300 + 25 * 16);
  // LK owns the MT6360 bus pins (202, 203). If they are not I2C, touch nothing.
  if (((*Detail >> 8) & 0xff) != 0x11) { return TOUCH_E_PINS; }

  T_WR32 (T_INFRA + 0x84, BIT11);              // I2C parent, then I2C5.
  T_WR32 (T_I2C_CG + 0xe04, BIT0);
  T_WR32 (T_TOPCK + 0x78, BIT31);              // SPI mux on, SPI6 gate open.
  T_WR32 (T_TOPCK + 0x04, BIT27);
  T_WR32 (T_INFRA + 0xc4, BIT30);
  T_US (10);

  TouchPin (20, FALSE);
  T_WR32 (T_GPIO + 0x04, BIT20 | BIT27);       // Reset and 1.8 V enable are outputs.
  T_WR32 (T_GPIO + 0x08, BIT21);
  TouchPinMode (20, 0);
  TouchPinMode (21, 0);
  TouchPinMode (27, 0);
  for (I = 0; I < 4; I++) { TouchPinMode (I, 1); }
  T_US (1000);
  TouchPin (27, TRUE);
  T_US (1000);

  if (!TouchLdoRead (0x0b, &A)) { return TOUCH_E_I2C; }
  *Detail = A;
  if ((A & 0x40) == 0) {
    // 3.0 V, then the card-detect polarity and enable, in the order Linux uses.
    if (!TouchLdoUpdate (0x0f, 0x7f, 0x2a) || !TouchLdoUpdate (0x0c, 0x80, 0x80) ||
        !TouchLdoUpdate (0x0c, 0x40, 0x40) || !TouchLdoUpdate (0x0b, 0x40, 0x40)) {
      return TOUCH_E_LDO;
    }
  }
  T_US (3000);
  if (!TouchLdoRead (0x0b, &A)) { return TOUCH_E_I2C; }
  *Detail = A;
  if ((A & 0x44) != 0x44) { return TOUCH_E_LDO; }

  TouchPin (20, TRUE);
  for (I = 0; I < 10; I++) {
    T_US (50000);
    R = TouchRead (0xa3, &A, 1);
    if (R == TOUCH_UP) { R = TouchRead (0x9f, &B, 1); }
    if (R == TOUCH_UP) {
      *Detail = ((UINT32)A << 8) | B;
      if (*Detail == 0x5652) { return TOUCH_UP; }
      R = TOUCH_E_ID;
    }
  }
  return R;
}

STATIC UINT32
TouchPoll (TOUCH_REPORT *Report)
{
  UINT8  D[T_REPORT + 1], *P;                  // D[n] is chip register n.
  UINT32 I, N, R, X, Y;
  R = TouchRead (0x01, D + 1, T_REPORT);
  if (R != TOUCH_UP) { return R; }
  Report->Count = 0;
  N = D[2] & 15;
  if (N > 10) { return TOUCH_E_STATUS; }       // All 0xff: controller not ready.
  for (I = 0; I < N && I < T_POINTS; I++) {
    P = D + 3 + 6 * I;
    if ((P[2] >> 4) >= 10) { break; }
    if ((P[0] >> 6) != 0 && (P[0] >> 6) != 2) { continue; }   // Lifted.
    X = ((UINT32)(P[0] & 15) << 12) | ((UINT32)P[1] << 4) | (P[4] >> 4);
    Y = ((UINT32)(P[2] & 15) << 12) | ((UINT32)P[3] << 4) | (P[4] & 15);
    if (X >= T_MAX_X || Y >= T_MAX_Y) { continue; }
    Report->Point[Report->Count].Id = P[2] >> 4;
    Report->Point[Report->Count].X = X;
    Report->Point[Report->Count++].Y = Y;
  }
  return TOUCH_UP;
}
#endif
