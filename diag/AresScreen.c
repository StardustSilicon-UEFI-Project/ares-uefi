/** @file  P0.3: ares K10 command-mode handoff only. No panel or clock setup.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Include/libfdt.h>
#include <Library/BaseMemoryLib.h>
#include "AresDiag.h"

#define FB       0x77620000U
#define VRAM     0x027e0000U
#define SPM      0x10006000U
#define OVL      0x14000000U
#define OVL2     0x14001000U
#define DSI      0x1400e000U
#define MMSYS    0x14116000U
#define MUTEX    0x14117000U
#define WIDTH    1080U
#define HEIGHT   2400U
#define RECT     ((HEIGHT << 16) | WIDTH)
#define REG(B,O) (*(volatile UINT32 *)(UINTN)((B)+(O)))
#define SYNC()   __asm__ volatile ("dsb sy" ::: "memory")
#define ARMED(T) (*(volatile UINT64 *)((UINTN)(T) + ARES_ARMED))
#define BLOCK(P,C,A) MatchRegion (Dt, fdt_path_offset (Dt, P), C, A, SIZE_4KB)
#define DSI_INTSTA       0x00cU
#define DSI_TE_READY     BIT2
#define DSI_FRAME_DONE   BIT4
#define DSI_UNDERRUN     BIT12
#define DSI_BUSY         BIT31
#define MMSYS_TRIGGER    0x0f0U
#ifdef ARES_DISPLAY_RETRY
#define SCREEN_TAG       0x36505344U // DSP6: same-device Linux checks, repeated frames.
#elif defined (ARES_DISPLAY_RELAXED)
#define SCREEN_TAG       0x35505344U // DSP5: wide timing bins, LK state recorded.
#elif defined (ARES_DISPLAY_TIMING)
#define SCREEN_TAG       0x34505344U // DSP4: finite duration follows display outcome.
#else
#define SCREEN_TAG       0x33505344U // DSP3
#endif
#define SCREEN_WAIT_MS   40U
#define SCREEN_MAX_POLLS 1000000U

typedef enum {
  ScreenDtRejected = 1, ScreenReady, ScreenProbeRejected, ScreenDrawing,
  ScreenChanged, ScreenBadClock, ScreenWaitTe, ScreenTeTimeout,
  ScreenBadStatus, ScreenTriggered, ScreenFrameTimeout, ScreenUnderrun, ScreenDone
#ifdef ARES_DISPLAY_RELAXED
  , ScreenNoPower, ScreenBadPipe, ScreenBadLayer
#endif
#ifdef ARES_DISPLAY_RETRY
  , ScreenBusy, ScreenBadMutex
#endif
} SCREEN_STEP;

typedef struct {
  UINT32 Tag;
  UINT32 Step;
  UINT32 IntStatus;
  UINT32 Address;
#ifdef ARES_DISPLAY_RELAXED
  UINT32 MutexMod;   // LK values, recorded but no longer required to match.
  UINT32 ActiveLines;
  UINT32 SizeCon;
#endif
#ifdef ARES_DISPLAY_RETRY
  UINT32 Attempts;
#endif
} SCREEN_TRACE;

#define SCREEN_TRACE_AT(T) ((volatile SCREEN_TRACE *)((UINTN)(T) + 0x208))

#ifdef ARES_DISPLAY_TIMING
// Encode only completed outcomes. An exception or an unclassified clock
// failure must not masquerade as a successful display transfer.
UINT32
AresScreenTimingSeconds (volatile ARES_TRACE *T)
{
  volatile SCREEN_TRACE *D = SCREEN_TRACE_AT (T);
  if ((T->Trap != 0) || (D->Tag != SCREEN_TAG)) { return 0; }
  switch (D->Step) {
#ifdef ARES_DISPLAY_RETRY
    case ScreenDtRejected:    return 10;
    case ScreenNoPower:       return 20;
    case ScreenBusy:          return 30;
    case ScreenBadPipe:       return 40;
    case ScreenBadLayer:
    case ScreenChanged:       return 50;
    case ScreenTeTimeout:     return 60;
    case ScreenBadMutex:      return 70;
    case ScreenBadStatus:
    case ScreenFrameTimeout:
    case ScreenUnderrun:      return 80;
    case ScreenDone:          return 90;
#elif defined (ARES_DISPLAY_RELAXED)
    case ScreenDtRejected:    return 10;
    case ScreenNoPower:       return 20;
    case ScreenBadPipe:       return 30;
    case ScreenBadLayer:
    case ScreenChanged:       return 40;
    case ScreenTeTimeout:     return 50;
    case ScreenBadStatus:
    case ScreenFrameTimeout:
    case ScreenUnderrun:      return 60;
    case ScreenDone:          return 70;
#else
    case ScreenDtRejected:    return 6;
    case ScreenProbeRejected:
    case ScreenChanged:       return 18;
    case ScreenTeTimeout:     return 26;
    case ScreenBadStatus:
    case ScreenFrameTimeout:
    case ScreenUnderrun:      return 34;
    case ScreenDone:          return 42;
#endif
    default:                  return 0;
  }
}
#endif

typedef struct { UINT32 Address, Pitch, Format; } SURFACE;
STATIC CONST struct { UINT32 Run, Color; } Logo[] = {
#include "Logo.h"
};

VOID
AresScreenArm (CONST VOID *Dt, INT32 Chosen, volatile ARES_TRACE *T)
{
  STATIC CONST CHAR8 Model[] = "k10_42_02_0a_dsc_cmd_lcm_drv";
  CONST UINT8 *Tag;
  CONST fdt32_t *P;
  INT32 N, Len;
  volatile SCREEN_TRACE *D = SCREEN_TRACE_AT (T);

  D->Step = ScreenDtRejected;
  D->Tag = SCREEN_TAG;
  // Packed videolfb is little-endian and not guaranteed 8-byte aligned.
  Tag = fdt_getprop (Dt, Chosen, "atag,videolfb", &Len);
  if (!Tag || Len < (INT32)(20 + sizeof (Model)) ||
      CompareMem (Tag + 20, Model, sizeof (Model)) ||
      CompareMem (Tag, "\x00\x00\x62\x77\x00\x00\x00\x00\x01\x00\x00\x00", 12) ||
      CompareMem (Tag + 16, "\x00\x00\x7e\x02", 4)) {
    return;
  }
  if (T->Original < FB + VRAM && T->Original + T->Total > FB) { return; }
  P = fdt_getprop (Dt, Chosen, "linux,initrd-start", &Len);
  if (!P || Len != 4 || fdt32_to_cpu (*P) != 0x51100000) { return; }
  P = fdt_getprop (Dt, Chosen, "linux,initrd-end", &Len);
  if (!P || Len != 4 || fdt32_to_cpu (*P) > FB || fdt32_to_cpu (*P) <= 0x51100000) { return; }
  N = fdt_path_offset (Dt, "/dsi@1400e000/panel1@0");
  if (N < 0 || fdt_node_check_compatible (Dt, N, "k10_42_02_0a_dsc_cmd,lcm") ||
      fdt_getprop (Dt, N, "status", &Len) != NULL) { return; }
  N = fdt_path_offset (Dt, "/reserved-memory/mblock-19-framebuffer");
  if (!MatchRegion (Dt, N, "mediatek,framebuffer", FB, VRAM) ||
      !BLOCK ("/sleep@10006000", "mediatek,sleep", SPM) ||
      !BLOCK ("/dispsys_config@14116000", "mediatek,mt6885-mmsys", MMSYS) ||
      !BLOCK ("/disp_mutex@14117000", "mediatek,disp_mutex0", MUTEX) ||
      !BLOCK ("/dsi@1400e000", "mediatek,dsi0", DSI) ||
      !BLOCK ("/disp_ovl@14000000", "mediatek,disp_ovl0", OVL) ||
      !BLOCK ("/disp_ovl@14001000", "mediatek,disp_ovl0_2l", OVL2)) { return; }
  SYNC ();
  D->Step = ScreenReady;
  ARMED (T) = 1;
}

// Accept a single, full-screen, uncompressed and unrotated 32-bit layer.
// Never substitute FB for a missing or remapped layer address.
STATIC BOOLEAN
Layer (UINT32 Base, SURFACE *S)
{
  UINT32 Src, I, Offset, Con, Address, Pitch;
  Src = REG (Base, 0x2c) & 15;
  if ((REG (Base, 0x324) & 7) != 0) { return FALSE; }
  if (!Src) { return TRUE; }
  if (S->Address || !(REG (Base, 0xc) & 1) || REG (Base, 0x20) != RECT ||
      (Src & (Src - 1)) || (Base == OVL2 && Src > 2) ||
      (REG (Base, 0x24) & (Src << 4))) { return FALSE; }
  for (I = 0; (1U << I) != Src; I++) { }
  Offset = Base + 32 * I;
  Con = REG (Offset, 0x30);
  Pitch = REG (Offset, 0x44) & 0xffff;
  Address = REG (Offset, 0xf40);
  if ((Con & (BIT9|BIT10|BIT23|BIT25|BIT28|BIT29)) ||
      ((Con >> 12 & 15) != 2 && (Con >> 12 & 15) != 3) ||
      REG (Offset, 0x38) != RECT || REG (Offset, 0x3c) || REG (Offset, 0x4c) ||
      (REG (Offset, 0x40) & 31) || !(REG (Offset, 0xc0) & 1) ||
      (Pitch != 4320 && Pitch != 4352) || (Address & 3) ||
      Address < FB || Address > FB + VRAM - HEIGHT * Pitch) { return FALSE; }
  S->Address = Address;
  S->Pitch = Pitch / 4;
  S->Format = Con & (BIT24 | 0xf000);
  return TRUE;
}

#ifdef ARES_DISPLAY_RELAXED
#define PROBE_PARAM      , volatile SCREEN_TRACE *D
#define PROBE_ARG        , D
#define PROBE_AT(X)      D->Step = (X)
#else
#define PROBE_PARAM
#define PROBE_ARG
#define PROBE_AT(X)
#endif

STATIC BOOLEAN
Probe (SURFACE *S PROBE_PARAM)
{
  UINT32 P, Q, G, Mod;
  PROBE_AT (ScreenNoPower);
  P = REG (SPM, 0x16c);
  Q = REG (SPM, 0x170);
  if (P == MAX_UINT32 || Q == MAX_UINT32 || !(P & Q & BIT20)) { return FALSE; }
  G = REG (MMSYS, 0x100);
  if ((G & (BIT19|BIT30)) || (REG (MMSYS, 0x110) & (BIT8|BIT12))) { return FALSE; }
  Mod = REG (MUTEX, 0x30);
#ifdef ARES_DISPLAY_RETRY
  // Gate only on what the same-device Linux driver requires of LK: idle DSI,
  // command mode, DSC packets and a bounded layer. Mutex state is recorded.
  D->MutexMod = Mod;
  D->ActiveLines = REG (DSI, 0x2c);
  D->SizeCon = REG (DSI, 0x38);
  PROBE_AT (ScreenBusy);
  if (REG (DSI, 0xc) & BIT31) { return FALSE; }
  PROBE_AT (ScreenBadPipe);
  if ((REG (DSI, 0x14) & 3) || (REG (DSI, 0x1c) & 0x77fff) != (5U << 16 | WIDTH)) { return FALSE; }
  PROBE_AT (ScreenBadLayer);
  S->Address = 0;
  if (!(G & BIT16) && Layer (OVL2, S) && S->Address) { return TRUE; }
  S->Address = 0;
  return !(G & BIT2) && Layer (OVL, S) && S->Address;
#endif
#ifdef ARES_DISPLAY_RELAXED
  // DSC0 membership, VACT_NL and SIZE_CON differ between MediaTek drivers and
  // are unknown for this LK. Record them and reuse whatever LK last displayed.
  PROBE_AT (ScreenBadPipe);
  D->MutexMod = Mod;
  D->ActiveLines = REG (DSI, 0x2c);
  D->SizeCon = REG (DSI, 0x38);
  if (!(Mod & BIT2) || !(Mod & 3) ||
      (Mod & ~(0x02000ff7U | BIT29)) || REG (MUTEX, 0x34) ||
      (REG (MUTEX, 0x2c) & 7) || (REG (DSI, 0xc) & BIT31) ||
      (REG (DSI, 0x10) & (BIT0|BIT2|BIT4)) || (REG (DSI, 0x14) & 0x1e0003) ||
      (REG (DSI, 0x1c) & 0x77fff) != (5U << 16 | WIDTH)) { return FALSE; }
#else
  // Single-shot path only: no WDMA/writeback, second pipe or extra MDP members.
  if ((Mod & (BIT2|BIT29)) != (BIT2|BIT29) || !(Mod & 3) ||
      (Mod & ~(0x02000ff7U | BIT29)) || REG (MUTEX, 0x34) ||
      (REG (MUTEX, 0x2c) & 7) || (REG (DSI, 0xc) & BIT31) ||
      (REG (DSI, 0x10) & (BIT0|BIT2|BIT4)) || (REG (DSI, 0x14) & 0x1e0003) ||
      REG (DSI, 0x2c) != HEIGHT || (REG (DSI, 0x1c) & 0x77fff) != (5U << 16 | WIDTH) ||
      REG (DSI, 0x38) != ((HEIGHT << 16) | (WIDTH/3))) { return FALSE; }
#endif
  PROBE_AT (ScreenBadLayer);
  S->Address = 0;
  if ((Mod & 1) && ((G & BIT2) || !Layer (OVL, S))) { return FALSE; }
  if ((Mod & 2) && ((G & BIT16) || !Layer (OVL2, S))) { return FALSE; }
  return S->Address != 0;
}

STATIC UINT32
Pixel (SURFACE *S, UINT32 Rgb)
{
  if (S->Format & BIT24) {
    Rgb = ((Rgb & 255) << 16) | (Rgb & 0xff00) | (Rgb >> 16);
  }
  return (S->Format & BIT12) ? (Rgb << 8) | 255 : Rgb | 0xff000000U;
}

STATIC VOID
Span (SURFACE *S, UINT32 X, UINT32 Y, UINT32 Count, UINT32 Color)
{
  volatile UINT32 *D;
  UINT32 V;
  if (Y >= HEIGHT || X >= WIDTH || Count > WIDTH-X) { return; }
  D = (volatile UINT32 *)(UINTN)S->Address + Y*S->Pitch + X;
  V = Pixel (S, Color);
  while (Count--) { *D++ = V; }
}

STATIC VOID
Fill (SURFACE *S, UINT32 Top, UINT32 Bottom, UINT32 Color)
{
  while (Top < Bottom) { Span (S, 0, Top++, WIDTH, Color); }
}

// Original 5x7 uppercase glyphs. One character cell is 24 x 48 pixels.
STATIC CONST CHAR8 Alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ!:.-+#/";
STATIC CONST UINT8 Glyphs[][7] = {
  {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
  {2,6,10,18,31,2,2},{31,16,16,30,1,1,30},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
  {14,17,17,14,17,17,14},{14,17,17,15,1,1,14},
  {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{15,16,16,16,16,16,15},
  {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
  {15,16,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
  {7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
  {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
  {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
  {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
  {17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
  {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
  {4,4,4,4,4,0,4},{0,4,4,0,4,4,0},{0,0,0,0,0,0,4},{0,0,0,31,0,0,0},
  {0,4,4,31,4,4,0},{10,10,31,10,31,10,10},{1,1,2,4,8,16,16}
};
STATIC_ASSERT (ARRAY_SIZE (Glyphs) + 1 == sizeof (Alphabet), "font");
#define WHITE 0xfffafaU
#define GOLD  0xffcc55U
#define CYAN  0x8ae9ffU

STATIC VOID
Text (SURFACE *S, UINT32 Col, UINT32 Row, CONST CHAR8 *Str, UINT32 Color)
{
  UINT32 I, X, Y, J;
  for (; *Str && Col < 43; Str++, Col++) {
    for (I = 0; Alphabet[I] && Alphabet[I] != *Str; I++) { }
    if (!Alphabet[I]) { continue; }
    for (Y = 0; Y < 7; Y++) {
      for (X = 0; X < 5; X++) {
        if (!(Glyphs[I][Y] & (16U >> X))) { continue; }
        for (J = 0; J < 4; J++) {
          Span (S, 26 + Col*24 + X*4, 58 + Row*48 + Y*4 + J, 4, Color);
        }
      }
    }
  }
}

STATIC VOID
Hex (SURFACE *S, UINT32 Col, UINT32 Row, UINT64 V, UINT32 Digits)
{
  CHAR8 Buf[17];
  Buf[Digits] = 0;
  while (Digits) { Buf[--Digits] = Alphabet[V & 15]; V >>= 4; }
  Text (S, Col, Row, Buf, WHITE);
}

STATIC CONST CHAR8 *
Kind (volatile ARES_TRACE *T)
{
  switch (T->Vector & 3) {
    case 1: return "IRQ";
    case 2: return "FIQ";
    case 3: return "SERROR";
  }
  switch ((T->Esr >> 26) & 63) {
    case 0: return "UNKNOWN EC";
    case 7: return "FP SIMD TRAP";
    case 0xe: return "ILLEGAL STATE";
    case 0x18: return "SYSREG TRAP";
    case 0x20: case 0x21: return "INST ABORT";
    case 0x22: return "PC ALIGN";
    case 0x24: case 0x25: return "DATA ABORT";
    case 0x26: return "SP ALIGN";
    case 0x2f: return "SERROR";
    case 0x3c: return "BRK";
    default: return "SYNCHRONOUS";
  }
}

// The pinned SEC TE header precedes the first section. Fail closed on layout
// changes; do not accept any random FD word as a return address.
STATIC BOOLEAN
CallSite (UINT64 Link)
{
  CONST UINT8 *Te = (CONST UINT8 *)(UINTN)0x40101738;
  UINT32 Size, Op;
  if (CompareMem (Te, "VZ\x64\xaa", 4) || CompareMem (Te+40, ".text\0", 6) ||
      *(CONST UINT32 *)(Te+60) != 0x800 || Link < 0x40101804 || (Link & 3)) { return FALSE; }
  Size = *(CONST UINT32 *)(Te+56);
  if (Size > 0x40000 || Link - 0x40101800 > Size) { return FALSE; }
  Op = *(CONST UINT32 *)(UINTN)(Link-4);
  return (Op >> 26) == 0x25 || (Op & 0xfffffc1fU) == 0xd63f0000U;
}

STATIC VOID
Fault (SURFACE *S, volatile ARES_TRACE *T)
{
  volatile UINT64 *Regs = (volatile UINT64 *)(T + 1);
  UINT64 Fp, Link, Next, Sp = T->ExceptionSp;
  UINT32 I, Col, Row;
  CHAR8 Name[] = "X00";
  Text (S, 0, 1, "!!!! AARCH64 EXCEPTION:", WHITE);
  Text (S, 24, 1, Kind (T), WHITE);
  Text (S, 38, 1, "!!!!", WHITE);
  Text (S, 0, 4, "ESR                   VECTOR    EC", GOLD);
  Hex (S, 4, 4, T->Esr, 16); Hex (S, 29, 4, T->Vector, 2); Hex (S, 35, 4, T->Esr >> 26, 2);
  Text (S, 0, 5, "ELR                   SPSR", GOLD);
  Hex (S, 4, 5, T->Elr, 16); Hex (S, 27, 5, T->Spsr, 16);
  Text (S, 0, 6, "FAR                   SP", GOLD);
  Hex (S, 4, 6, T->Far, 16); Hex (S, 27, 6, Sp, 16);
  Text (S, 0, 8, "GENERAL REGISTERS / HEX", CYAN);
  for (I = 0; I < 31; I++) {
    Col = (I & 1) * 22; Row = 9 + I/2;
    Name[1] = '0' + I/10; Name[2] = '0' + I%10;
    Text (S, Col, Row, Name, GOLD);
    Hex (S, Col+4, Row, Regs[I], 16);
  }
  Text (S, 0, 26, "FRAME CHAIN / CALL PC          FD OFFSET", CYAN);
  Fp = Regs[29];
  for (I = 0; I < 12; I++) {
    if (Sp < 0x400f4000 || (Sp & 15) || Fp < Sp || Fp > 0x400ffff0 || (Fp & 15)) { break; }
    Next = *(CONST UINT64 *)(UINTN)Fp;
    Link = *(CONST UINT64 *)(UINTN)(Fp + 8);
    if (!CallSite (Link)) { break; }
    Text (S, 0, 27+I, "#                     FD +", GOLD);
    Hex (S, 1, 27+I, I, 2); Hex (S, 5, 27+I, Link-4, 16);
    Hex (S, 31, 27+I, Link-4-T->Fd, 8);
    if (Next <= Fp) { I++; break; }
    Fp = Next;
  }
  if (!I) { Text (S, 0, 27, "NO VERIFIED FRAME", GOLD); }
  Text (S, 0, 40, "RAW ESR AND FAR MAY NOT APPLY TO VECTOR", GOLD);
}

STATIC VOID
Render (SURFACE *S, volatile ARES_TRACE *T)
{
  UINT32 I, Pos;
  if (!T->Trap && !T->Reason && T->HobOk == ARES_HOB_MAGIC && T->Kicks) {
    Fill (S, 0, HEIGHT, 0);
    for (I = 0; I < ARRAY_SIZE (Logo); I++) {
      Pos = Logo[I].Run >> 10;
      Span (S, Pos % WIDTH, Pos / WIDTH, Logo[I].Run & 1023, Logo[I].Color);
    }
    return;
  }
  Fill (S, 0, 191, 0xb01731);
  Fill (S, 191, HEIGHT, 0x260911);
  if (T->Trap) {
    Fault (S, T);
  } else {
    Text (S, 1, 1, "!!!! AARCH64 INITIALIZATION FAILED !!!!", WHITE);
    Text (S, 1, 10, "STARDUST SILICON / ARES / SEC", CYAN);
    Text (S, 1, 13, "REASON", GOLD); Hex (S, 10, 13, T->Reason, 2);
    switch (T->Reason) {
      case WHY_HOB: Text (S, 15, 13, "HOB CHECK", WHITE); break;
      case WHY_WDT_DT: Text (S, 15, 13, "WDT DEVICE TREE", WHITE); break;
      case WHY_WDT_MODE: Text (S, 15, 13, "WDT MODE", WHITE); break;
      case WHY_TIMER: Text (S, 15, 13, "COUNTER", WHITE); break;
    }
    Text (S, 1, 16, "WDT MODE", GOLD); Hex (S, 13, 16, T->Mode, 8);
    Text (S, 1, 17, "CNTFRQ", GOLD); Hex (S, 13, 17, T->Frequency, 16);
    Text (S, 1, 18, "RELOADS", GOLD); Hex (S, 13, 18, T->Kicks, 2);
    Text (S, 1, 21, "CHECK FAILED / NO CPU EXCEPTION", CYAN);
  }
  Text (S, 0, 3, "EL    STAGE      REASON      ARES SEC P0.3", CYAN);
  Hex (S, 3, 3, T->El, 1); Hex (S, 12, 3, T->Stage, 2); Hex (S, 24, 3, T->Reason, 2);
  Text (S, 0, 43, "HALTED / PHOTOGRAPH THIS SCREEN", WHITE);
}

STATIC UINT64
ScreenCounter (VOID)
{
  UINT64 V;
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (V) :: "memory");
  return V;
}

// Poll the raw event latch with CPU interrupts still masked. Keep the existing
// INTEN, DSI link mode and TE routing. Both clock and poll count bound waits.
STATIC SCREEN_STEP
WaitEvent (volatile SCREEN_TRACE *D, UINT64 Budget, BOOLEAN Te)
{
  UINT64 Start = ScreenCounter (), Now, Last = Start;
  UINT32 I, Status;

  for (I = 0; I < SCREEN_MAX_POLLS; I++) {
    Now = ScreenCounter ();
    if (Now < Last) { return ScreenBadClock; }
    if (Now - Start >= Budget) { break; }
    Last = Now;
    Status = REG (DSI, DSI_INTSTA);
    D->IntStatus = Status;
    if (Status == MAX_UINT32) { return ScreenBadStatus; }
    if (!Te && (Status & DSI_UNDERRUN)) { return ScreenUnderrun; }
    if (!(Status & DSI_BUSY) && (Status & (Te ? DSI_TE_READY : DSI_FRAME_DONE))) {
      return ScreenDone;
    }
  }
  return Te ? ScreenTeTimeout : ScreenFrameTimeout;
}

VOID
AresScreenShow (volatile ARES_TRACE *T)
{
  SURFACE S, Again;
  UINT32 Trigger;
  UINT64 Frequency, Budget;
  SCREEN_STEP Step;
  volatile SCREEN_TRACE *D = SCREEN_TRACE_AT (T);

  if (ARMED (T) != 1) { return; }
  ARMED (T) = 2; // no recursion into a faulting display bus
  D->Step = ScreenProbeRejected;
  SYNC ();
  if (!Probe (&S PROBE_ARG)) { return; }
  D->Address = S.Address;
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Frequency));
  if (Frequency < 1000000 || Frequency > 1000000000) {
    D->Step = ScreenBadClock;
    return;
  }
  Budget = Frequency * SCREEN_WAIT_MS / 1000;
  D->Step = ScreenDrawing;
#ifdef ARES_DISPLAY_RETRY
  // Pixels are already in place on a retry; a trap still draws its report.
  if (D->Attempts++ == 0 || T->Trap) { Render (&S, T); }
#else
  Render (&S, T);
#endif
  SYNC ();
  if (!Probe (&Again PROBE_ARG) || S.Address != Again.Address || S.Pitch != Again.Pitch || S.Format != Again.Format) {
    D->Step = ScreenChanged;
    return;
  }

  // INTSTA is write-zero-to-clear. Do not clear unrelated pending events.
  D->Step = ScreenWaitTe;
  REG (DSI, DSI_INTSTA) = ~(UINT32)DSI_TE_READY;
  SYNC ();
  Step = WaitEvent (D, Budget, TRUE);
  if (Step != ScreenDone) {
    D->Step = Step;
#ifdef ARES_DISPLAY_RETRY
    ARMED (T) = 1;
#endif
    return;
  }
  Trigger = REG (MMSYS, MMSYS_TRIGGER);
  if (Trigger == MAX_UINT32) { D->Step = ScreenBadStatus; return; }
  REG (DSI, DSI_INTSTA) = ~(UINT32)(DSI_FRAME_DONE | DSI_UNDERRUN);
  SYNC ();
  D->IntStatus = REG (DSI, DSI_INTSTA);
  if (D->IntStatus & (DSI_FRAME_DONE | DSI_UNDERRUN | DSI_BUSY)) {
    D->Step = ScreenBadStatus;
    return;
  }
  // Submit only a memory-write packet. No PLL, PHY, DSC, route or reset writes.
  REG (MUTEX, 0x20) = 1;
  SYNC ();
  REG (MMSYS, MMSYS_TRIGGER) = Trigger | BIT0;
  SYNC ();
  REG (DSI, 0x200) = 0x002c3909;
  REG (DSI, 0x60) = 1;
  SYNC ();
  REG (DSI, 0) = 0;
  SYNC ();
  D->Step = ScreenTriggered;
  REG (DSI, 0) = 1;
  SYNC ();
  Step = WaitEvent (D, Budget, FALSE);
  D->Step = Step;
#ifdef ARES_DISPLAY_RETRY
  if (Step != ScreenDone && (!(D->MutexMod & BIT2) || !(D->MutexMod & 3))) { D->Step = ScreenBadMutex; }
  ARMED (T) = 1;
#else
  if (Step == ScreenDone) { ARMED (T) = 1; }
#endif
  SYNC ();
}

#ifdef ARES_DISPLAY_RETRY
// Retry failures for five seconds, then refresh once per second only after a
// completed frame. The reported outcome is the first one, or Done if any.
VOID
AresScreenRetry (volatile ARES_TRACE *T, UINT32 Second)
{
  volatile SCREEN_TRACE *D = SCREEN_TRACE_AT (T);
  UINT32 Step = D->Step, Status = D->IntStatus;
  if (Second > 5 && Step != ScreenDone) { return; }
  AresScreenShow (T);
  if (D->Step != ScreenDone) { D->Step = Step; D->IntStatus = Status; }
}
#endif
