/* Multi-touch HID reports built from the firmware touch mailbox. No Windows
 * headers here, so the host test covers the same code as the driver.
 * The report descriptor layout is adapted from HimaxTouch/ReportDescriptor.h of
 * the MT6789 (Teclast T70 Pro) Windows port, BSD-2-Clause-Patent.
 * SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef ARES_TOUCH_REPORT_H
#define ARES_TOUCH_REPORT_H
#include "../../diag/shell/AresTouchBox.h"

#define AT_WIDTH      1200u
#define AT_HEIGHT     500u
#define AT_TOUCH_ID   1
#define AT_FEATURE_ID 2
#define AT_TIP        1      /* Bit 0 tip switch, bit 1 in range. */
#define AT_RANGE      2

#pragma pack(push, 1)
typedef struct { unsigned char Id, Flags; unsigned short X, Y; } AT_CONTACT;
typedef struct {
  unsigned char  ReportId, Count;
  AT_CONTACT     Contact[ARES_TOUCH_POINTS];
  unsigned short ScanTime;             /* 100 us units. */
} AT_REPORT;
#pragma pack(pop)
typedef struct { unsigned Count; AT_CONTACT Contact[ARES_TOUCH_POINTS]; } AT_STATE;
typedef char AT_REPORT_MUST_BE_22[sizeof(AT_REPORT) == 22 ? 1 : -1];

/* 1200 x 500 GOP pixels cover about 154.4 x 64.3 mm of the panel. */
#define AT_FINGER \
  0x05,0x0d,0x09,0x22,0xa1,0x02, \
  0x09,0x51,0x15,0x00,0x25,0x0f,0x75,0x08,0x95,0x01,0x81,0x02, \
  0x09,0x42,0x09,0x32,0x25,0x01,0x75,0x01,0x95,0x02,0x81,0x02, \
  0x75,0x06,0x95,0x01,0x81,0x03, \
  0x05,0x01,0x55,0x0e,0x65,0x11,0x35,0x00,0x75,0x10, \
  0x09,0x30,0x46,0x08,0x06,0x26,0xaf,0x04,0x81,0x02, \
  0x09,0x31,0x46,0x83,0x02,0x26,0xf3,0x01,0x81,0x02, \
  0x55,0x00,0x65,0x00,0x45,0x00,0xc0

static const unsigned char AtDescriptor[] = {
  0x05,0x0d,0x09,0x04,0xa1,0x01,
  0x85,AT_FEATURE_ID,0x09,0x55,0x15,0x00,0x25,ARES_TOUCH_POINTS,0x75,0x08,0x95,0x01,0xb1,0x02,
  0x85,AT_TOUCH_ID,0x09,0x54,0x81,0x02,
  AT_FINGER, AT_FINGER, AT_FINGER,
  0x05,0x0d,0x09,0x56,0x55,0x0c,0x66,0x01,0x10,0x35,0x00,0x47,0xff,0xff,0x00,0x00,
  0x27,0xff,0xff,0x00,0x00,0x75,0x10,0x95,0x01,0x81,0x02,
  0xc0
};

static const AT_CONTACT *AtFind(const AT_STATE *S, unsigned Id)
{
  unsigned I;
  for (I = 0; I < S->Count; I++) { if (S->Contact[I].Id == Id) { return &S->Contact[I]; } }
  return 0;
}

/* Contacts from the mailbox. A finger may not land in the status bar below the
 * desktop, but one that slides there stays down at the edge. */
static void AtRead(const ARES_TOUCH_BOX *Box, const AT_STATE *Last, AT_STATE *Now)
{
  unsigned I, X, Y;
  Now->Count = 0;
  for (I = 0; I < Box->Count && I < ARES_TOUCH_POINTS; I++) {
    X = Box->Point[I].X; Y = Box->Point[I].Y;
    if (Box->Point[I].Id > 15 || AtFind(Now, Box->Point[I].Id)) { continue; }
    if ((X >= AT_WIDTH || Y >= AT_HEIGHT) && !AtFind(Last, Box->Point[I].Id)) { continue; }
    Now->Contact[Now->Count].Id    = (unsigned char)Box->Point[I].Id;
    Now->Contact[Now->Count].Flags = AT_TIP | AT_RANGE;
    Now->Contact[Now->Count].X     = (unsigned short)(X < AT_WIDTH ? X : AT_WIDTH - 1);
    Now->Contact[Now->Count++].Y   = (unsigned short)(Y < AT_HEIGHT ? Y : AT_HEIGHT - 1);
  }
}

/* Builds the next report and advances Last. Call until it returns 0. Lifts are
 * reported before new fingers, so a frame never exceeds the contact maximum. */
static int AtNext(AT_STATE *Last, const AT_STATE *Now, int *Moved, AT_REPORT *R)
{
  unsigned I, Lifted = 0, Fresh = 0;
  AT_STATE Kept;
  const AT_CONTACT *C;
  for (I = 0; I < Last->Count; I++) { Lifted += !AtFind(Now, Last->Contact[I].Id); }
  for (I = 0; I < Now->Count; I++)  { Fresh  += !AtFind(Last, Now->Contact[I].Id); }
  if (!Lifted && !Fresh && (*Moved || !Now->Count)) { return 0; }
  *Moved = 1;
  for (I = 0; I < sizeof(*R); I++) { ((unsigned char *)R)[I] = 0; }
  R->ReportId = AT_TOUCH_ID;
  if (Lifted) {
    Kept.Count = 0;
    for (I = 0; I < Last->Count; I++) {
      C = AtFind(Now, Last->Contact[I].Id);
      R->Contact[I] = C ? *C : Last->Contact[I];
      if (C) { Kept.Contact[Kept.Count++] = *C; } else { R->Contact[I].Flags = 0; }
    }
    R->Count = (unsigned char)Last->Count;
    *Last = Kept;
  } else {
    for (I = 0; I < Now->Count; I++) { R->Contact[I] = Now->Contact[I]; }
    R->Count = (unsigned char)Now->Count;
    *Last = *Now;
  }
  return 1;
}
#endif
