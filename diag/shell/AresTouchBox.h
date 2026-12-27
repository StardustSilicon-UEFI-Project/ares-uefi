/** @file  Touch mailbox: written by the spare core, read as a firmware variable.
    Shared with the Windows program, so plain unsigned int only.
    SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef ARES_TOUCH_BOX_H
#define ARES_TOUCH_BOX_H
#define ARES_TOUCH_MAGIC  0x48435441U   // "ATCH"
#define ARES_TOUCH_POINTS 3
typedef struct {
  unsigned int Magic;
  unsigned int Seq;              // Odd while being written.
  unsigned int Step, Detail;     // TouchPower result, 0x10 means running.
  unsigned int Polls, Errors, LastError;
  unsigned int Count;            // Fingers down.
  unsigned int X, Y;             // First finger, in landscape GOP pixels.
  unsigned int Width, Height;    // GOP size. Y may reach into the status bar.
  struct { unsigned int Id, X, Y; } Point[ARES_TOUCH_POINTS];   // Count entries are valid.
} ARES_TOUCH_BOX;
#endif
