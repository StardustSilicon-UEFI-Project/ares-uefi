/* Host test: the real AresTouch.h against small I2C5/MT6360, GPIO and SPI6 models. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define STATIC static
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
#define BIT0 1u
#define BIT1 2u
#define BIT2 4u
#define BIT3 8u
#define BIT4 0x10u
#define BIT5 0x20u
#define BIT11 (1u<<11)
#define BIT12 (1u<<12)
#define BIT13 (1u<<13)
#define BIT16 (1u<<16)
#define BIT17 (1u<<17)
#define BIT20 (1u<<20)
#define BIT21 (1u<<21)
#define BIT27 (1u<<27)
#define BIT30 (1u<<30)
#define BIT31 (1u<<31)
typedef uint8_t UINT8, BOOLEAN; typedef uint16_t UINT16; typedef uint32_t UINT32; typedef uint64_t UINT64;

static struct {
  UINT32 gmode[32], dir, dout, i2c[64], spi[16], spicg, muxoff, i2ccg, i2cpar;
  UINT8 ldo[64], order[16], reg[256], out[32], in[8], tx[64], rx[64];
  unsigned norder, nout, nin, rin, ntx, rrx, us, badaddr, badcrc_w;
  int nack, hang, crcbad, spihang, spicrc, wrongid, stat, pgfail, ldostuck;
} m;
static UINT16 crc16 (const UINT8 *p, unsigned n)
{ UINT16 c = 0xffff; while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0x8408 : c >> 1; } return c; }
static UINT8 crc8 (const UINT8 *p, unsigned n)
{ UINT8 c = 0; while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c & 0x80 ? c << 1 ^ 7 : c << 1; } return c; }
static int powered (void)
{ return (m.ldo[0xb] & 0x44) == 0x44 && (m.dout & BIT27) && (m.dout & BIT20) && (m.dir & (BIT20|BIT27)) == (BIT20|BIT27); }

static void i2c_start (void) {
  UINT8 b[4]; unsigned len = m.i2c[0x14/4];
  m.nin = m.rin = 0;
  if (m.i2ccg || m.i2cpar || m.hang) return;
  if (m.nack || m.i2c[1] != 0xc8) { m.i2c[3] = 3; return; }
  UINT8 reg = m.out[0];
  if (m.i2c[0x18/4] == 2) {
    b[0] = 0xc9; b[1] = reg; b[2] = m.ldo[reg & 63];
    m.in[0] = b[2]; m.in[1] = crc8 (b, 3) ^ m.crcbad; m.nin = 2;
  } else {
    b[0] = 0xc8; b[1] = reg; b[2] = m.out[1];
    if (len != 4 || crc8 (b, 3) != m.out[2]) m.badcrc_w++;
    else if (!m.ldostuck) {
      m.ldo[reg & 63] = b[2]; m.order[m.norder++ & 15] = reg;
      if (reg == 0xb) m.ldo[0xb] = (b[2] & ~4) | ((b[2] & 0x40) && !m.pgfail ? 4 : 0);
    }
  }
  m.i2c[3] = 1;
}
static void spi_start (void) {
  unsigned n = (m.spi[1] >> 16 & 0x3ff) + 1, d = n - 9, i;
  memset (m.rx, 0xff, sizeof m.rx); m.rrx = 0;
  if (m.spihang || m.spicg || m.muxoff) return;
  if (powered () && (m.gmode[0] & 0xffff) == 0x1111 && m.tx[1] == 0xa0 && m.tx[3] == d) {
    m.rx[3] = m.stat;
    for (i = 0; i < d; i++) m.rx[7 + i] = m.reg[(m.tx[0] + i) & 255];
    UINT16 c = crc16 (m.rx + 7, d) ^ m.spicrc; m.rx[7 + d] = c; m.rx[8 + d] = c >> 8;
  }
  m.spi[7] = 1;
}
static UINT32 rd (UINT32 a) {
  if (a >= 0x10005300 && a < 0x10005500 && !(a & 15)) return m.gmode[(a - 0x10005300) / 16];
  if ((a & ~0xffu) == 0x1101d000) {
    unsigned o = a & 255;
    if (o == 0x1c) { UINT32 v = m.spi[7]; m.spi[7] = 0; return v; }
    if (o == 0x14) { UINT32 v; memcpy (&v, m.rx + m.rrx, 4); m.rrx += 4; return v; }
    return m.spi[o / 4 & 15];
  }
  if ((a & ~0xffu) == 0x11f00000) { if ((a & 255) == 0) return m.rin < m.nin ? m.in[m.rin++] : 0xee; return m.i2c[(a & 255) / 4]; }
  m.badaddr++; return 0;
}
static void wr (UINT32 a, UINT32 v) {
  if (a >= 0x10005300 && a < 0x10005500 && !(a & 15)) { m.gmode[(a - 0x10005300) / 16] = v; return; }
  if ((a & ~0xffu) == 0x1101d000) {
    unsigned o = a & 255;
    if (o == 0x10) { if (m.ntx < 64) { memcpy (m.tx + m.ntx, &v, 4); m.ntx += 4; } return; }
    if (o == 0x18) { if (v & BIT2) m.ntx = 0; if (v & 1) spi_start (); m.spi[6] = v & ~1u; return; }
    m.spi[o / 4 & 15] = v; return;
  }
  if ((a & ~0xffu) == 0x11f00000) {
    unsigned o = a & 255;
    if (o == 0) { if (m.nout < 32) m.out[m.nout++] = v; }
    else if (o == 0x0c) m.i2c[3] &= ~v;
    else if (o == 0x38) m.nout = 0;
    else if (o == 0x24) i2c_start ();
    else m.i2c[o / 4] = v;
    return;
  }
  switch (a) {
  case 0x10005004: m.dir |= v; return;
  case 0x10005008: m.dir &= ~v; return;
  case 0x10005104: m.dout |= v; return;
  case 0x10005108: m.dout &= ~v; return;
  case 0x10001084: if (v & BIT11) m.i2cpar = 0; return;
  case 0x11f02e04: if (v & 1) m.i2ccg = 0; return;
  case 0x10000078: if (v & BIT31) m.muxoff = 0; return;
  case 0x10000004: return;
  case 0x100010c4: if (v & BIT30) m.spicg = 0; return;
  }
  m.badaddr++;
}
#define T_RD32(A) rd (A)
#define T_WR32(A,V) wr (A, V)
#define T_RD16(A) ((UINT16)rd (A))
#define T_WR16(A,V) wr (A, (UINT16)(V))
#define T_RD8(A) ((UINT8)rd (A))
#define T_WR8(A,V) wr (A, (UINT8)(V))
#define T_US(U) (m.us += (U))
#define T_LOG(...) ((void)0)
#include "shell/AresTouch.h"

static int bad; static UINT32 det;
static void check (const char *n, int ok) { printf ("%s %s\n", ok ? "PASS" : "FAIL", n); bad |= !ok; }
static void fresh (int on) {
  memset (&m, 0, sizeof m);
  m.gmode[25] = 0x1100; m.spicg = m.muxoff = m.i2ccg = m.i2cpar = 1;
  m.reg[0xa3] = 0x56; m.reg[0x9f] = 0x52;
  m.ldo[0xb] = on ? 0x44 : 0; m.ldo[0xf] = 0x55; m.ldo[0xc] = 0x03;
}
static void point (int i, int ev, int id, unsigned x, unsigned y) {
  UINT8 *p = m.reg + 3 + 6 * i;
  p[0] = ev << 6 | x >> 12; p[1] = x >> 4; p[2] = id << 4 | y >> 12; p[3] = y >> 4; p[4] = (x & 15) << 4 | (y & 15);
}
int main (void) {
  TOUCH_REPORT r; int i;
  fresh (0); check ("cold power-up finds the chip", TouchPower (&det) == TOUCH_UP && det == 0x5652 && !m.badaddr && !m.badcrc_w);
  check ("voltage, polarity, detect, enable order", m.norder == 4 && !memcmp (m.order, "\x0f\x0c\x0c\x0b", 4) && m.ldo[0xf] == 0x2a && m.ldo[0xc] == 0xc3);
  fresh (1); check ("already on: supply not written", TouchPower (&det) == TOUCH_UP && m.norder == 0);
  fresh (0); m.gmode[25] = 0; check ("bus pins not I2C: nothing touched", TouchPower (&det) == TOUCH_E_PINS && m.spicg && !m.dir);
  fresh (0); m.nack = 1; check ("I2C NACK", TouchPower (&det) == TOUCH_E_I2C && !m.norder);
  fresh (0); m.hang = 1; check ("I2C hang bounded", TouchPower (&det) == TOUCH_E_I2C && m.us < 100000);
  fresh (0); m.crcbad = 1; check ("LDO read CRC", TouchPower (&det) == TOUCH_E_I2C && !m.norder);
  fresh (0); m.ldostuck = 1; check ("voltage not accepted: never enabled", TouchPower (&det) == TOUCH_E_LDO && !(m.ldo[0xb] & 0x40));
  fresh (0); m.pgfail = 1; check ("supply not good: reset stays low", TouchPower (&det) == TOUCH_E_LDO && !(m.dout & BIT20));
  fresh (0); m.spihang = 1; check ("SPI hang bounded", TouchPower (&det) == TOUCH_E_SPI && m.us < 1000000);
  fresh (0); m.spicrc = 1; check ("SPI CRC", TouchPower (&det) == TOUCH_E_CRC);
  fresh (0); m.stat = 0x20; check ("SPI status", TouchPower (&det) == TOUCH_E_STATUS);
  fresh (0); m.reg[0x9f] = 0; check ("wrong chip id", TouchPower (&det) == TOUCH_E_ID && det == 0x5600);
  fresh (0); TouchPower (&det);
  memset (m.reg + 1, 0xff, 63); m.reg[2] = 0; check ("no finger", TouchPoll (&r) == TOUCH_UP && r.Count == 0);
  m.reg[2] = 1; point (0, 0, 0, 0, 0); check ("corner 0,0", TouchPoll (&r) == TOUCH_UP && r.Count == 1 && !r.Point[0].X && !r.Point[0].Y);
  point (0, 2, 4, 17279, 38399); check ("corner max", TouchPoll (&r) == TOUCH_UP && r.Count == 1 && r.Point[0].X == 17279 && r.Point[0].Y == 38399 && r.Point[0].Id == 4);
  point (0, 1, 4, 100, 100); check ("lifted", TouchPoll (&r) == TOUCH_UP && r.Count == 0);
  m.reg[2] = 5; for (i = 0; i < 5; i++) point (i, 2, i, 1000 * i + 7, 2000 * i + 9);
  check ("five fingers: first three", TouchPoll (&r) == TOUCH_UP && r.Count == 3 && r.Point[2].X == 2007 && r.Point[2].Y == 4009);
  m.reg[2] = 1; point (0, 2, 0, 17280, 5); check ("out of range dropped", TouchPoll (&r) == TOUCH_UP && r.Count == 0);
  memset (m.reg, 0xff, 64); check ("all 0xff rejected", TouchPoll (&r) != TOUCH_UP);
  return bad;
}
