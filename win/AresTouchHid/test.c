/* Host test for Report.h. SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include "Report.h"

static ARES_TOUCH_BOX Box(unsigned N, const unsigned (*P)[3])
{
  ARES_TOUCH_BOX B = { ARES_TOUCH_MAGIC };
  B.Count = N;
  for (unsigned I = 0; I < N; I++) { B.Point[I].Id = P[I][0]; B.Point[I].X = P[I][1]; B.Point[I].Y = P[I][2]; }
  return B;
}

static AT_STATE  Last;
static AT_REPORT R[4];
static int Step(unsigned N, const unsigned (*P)[3])
{
  ARES_TOUCH_BOX B = Box(N, P);
  AT_STATE Now; int Moved = 0, K = 0;
  AtRead(&B, &Last, &Now);
  while (AtNext(&Last, &Now, &Moved, &R[K])) { assert(R[K].Count >= 1 && R[K].Count <= 3); assert(++K < 4); }
  return K;
}

/* Walks the descriptor: checks report sizes and that collections balance. */
static void Descriptor(void)
{
  unsigned Size = 0, Count = 0, Id = 0, Depth = 0, In = 0, Feature = 0, I = 0;
  while (I < sizeof(AtDescriptor)) {
    unsigned T = AtDescriptor[I++], L = (T & 3) == 3 ? 4 : T & 3, V = 0;
    for (unsigned J = 0; J < L; J++) { V |= (unsigned)AtDescriptor[I++] << (8 * J); }
    switch (T & 0xfc) {
      case 0x74: Size = V; break;
      case 0x94: Count = V; break;
      case 0x84: Id = V; break;
      case 0xa0: Depth++; break;
      case 0xc0: assert(Depth--); break;
      case 0x80: assert(Id == AT_TOUCH_ID); In += Size * Count; break;
      case 0xb0: assert(Id == AT_FEATURE_ID); Feature += Size * Count; break;
    }
  }
  assert(I == sizeof(AtDescriptor) && Depth == 0);
  assert(In == 8 * (sizeof(AT_REPORT) - 1) && Feature == 8);
  puts("PASS descriptor matches report layout");
}

int main(void)
{
  Descriptor();
  assert(Step(0, 0) == 0);
  assert(Step(1, (const unsigned[][3]){{0, 10, 20}}) == 1 && R[0].Contact[0].Flags == 3 && R[0].Contact[0].Y == 20);
  assert(Step(1, (const unsigned[][3]){{0, 11, 21}}) == 1 && R[0].Contact[0].X == 11);
  assert(Step(2, (const unsigned[][3]){{0, 11, 21}, {1, 900, 400}}) == 1 && R[0].Count == 2);
  puts("PASS down, move, second finger");
  assert(Step(1, (const unsigned[][3]){{1, 901, 401}}) == 1 && R[0].Count == 2);
  assert(R[0].Contact[0].Id == 0 && R[0].Contact[0].Flags == 0 && R[0].Contact[0].X == 11);
  assert(R[0].Contact[1].Id == 1 && R[0].Contact[1].Flags == 3 && R[0].Contact[1].X == 901);
  puts("PASS first finger lifts, second stays down");
  assert(Step(3, (const unsigned[][3]){{2, 1, 1}, {3, 2, 2}, {4, 3, 3}}) == 2);
  assert(R[0].Count == 1 && R[0].Contact[0].Flags == 0 && R[1].Count == 3);
  puts("PASS full swap stays within three contacts");
  assert(Step(0, 0) == 1 && R[0].Count == 3 && R[0].Contact[2].Flags == 0);
  assert(Step(0, 0) == 0);
  puts("PASS all lift once, then silence");
  assert(Step(1, (const unsigned[][3]){{0, 100, 520}}) == 0);
  assert(Step(1, (const unsigned[][3]){{0, 100, 499}}) == 1);
  assert(Step(1, (const unsigned[][3]){{0, 1250, 530}}) == 1 && R[0].Contact[0].X == 1199 && R[0].Contact[0].Y == 499);
  puts("PASS status bar landing ignored, slide clamps");
  return 0;
}
