/* Host test: the real AresUfs.h against the UFSHCI model. gcc -fsanitize=address,undefined */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ARES_UFS_HOST 1
#define STATIC static
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
#define BIT0 1u
#define BIT1 2u
#define BIT3 8u
#define BIT5 0x20u
#define BIT10 0x400u
#define BIT11 0x800u
#define BIT12 0x1000u
#define BIT13 0x2000u
#define BIT16 0x10000u
#define BIT24 0x1000000u
#define BIT28 0x10000000u
#define BIT29 0x20000000u
#define BIT30 0x40000000u
typedef uint8_t UINT8, BOOLEAN; typedef uint32_t UINT32; typedef uint64_t UINT64; typedef uintptr_t UINTN;
#include "shell/AresUfsModel.h"
static unsigned touched;
#define UFS_RD(O) (touched++, ModelRd (O))
#define UFS_WR(O, V) ModelWr (O, V)
#define CG_RD(O) ModelCgRd (O)
#define CG_WR(O, V) ModelCgWr (O, V)
#define UFS_DELAY(U) ((void)(U))
#define UFS_CLEAN(P, N) ((void)0)
#define UFS_INVAL(P, N) ((void)0)
#define UFS_KICK() ((void)0)
#define UFS_LOG(...) ((void)0)
#include "shell/AresUfs.h"
#define BLOCKS 1024u
static UINT8 *disk; static ARES_UFS u; static int bad;
static void fresh (void) { UINT8 *d = u.Dma; memset (&u, 0, sizeof u); u.Dma = d; ModelReset (disk, BLOCKS); }
static void check (const char *n, int ok) { printf ("%s %s\n", ok ? "PASS" : "FAIL", n); bad |= !ok; }
int main (void) {
  disk = aligned_alloc (4096, BLOCKS * 4096); u.Dma = aligned_alloc (4096, UFS_DMA_BYTES);
  for (unsigned i = 0; i < BLOCKS * 1024; i++) ((UINT32 *)disk)[i] = i * 2654435761u;
  fresh (); check ("start after unit attention", UfsStart (&u) == 0 && u.Blocks == BLOCKS && u.Step == UFS_UP);
  check ("1 MiB read", !UfsRead (&u, 7, 256) && !memcmp (u.Dma + UFS_DATA, disk + 7 * 4096, 1 << 20));
  check ("65 blocks across a PRD edge", !UfsRead (&u, 100, 65) && !memcmp (u.Dma + UFS_DATA, disk + 100 * 4096, 65 * 4096));
  check ("last block", !UfsRead (&u, BLOCKS - 1, 1) && !memcmp (u.Dma + UFS_DATA, disk + (BLOCKS - 1) * 4096, 4096));
  unsigned c = mM.Commands;
  check ("out of range never issued", UfsRead (&u, BLOCKS - 1, 2) && UfsRead (&u, ~0ull, 1) && UfsRead (&u, 0, 257) && mM.Commands == c);
  UINT8 w[10] = { 0x2a }; check ("write opcode never issued", UfsCommand (&u, w, 4096) && mM.Commands == c && !mM.Writes);
  UfsStop (&u); check ("stop halts list, later reads refused", !(mM.R[0x60 / 4] & 1) && UfsRead (&u, 0, 1));
  fresh (); mM.Cg2 = BIT28; mM.Cg3 = BIT5; check ("gated clocks enabled first", UfsStart (&u) == 0);
  fresh (); mM.R[0x34 / 4] = 0; check ("host off", UfsStart (&u) == UFS_E_HOST && !mM.Commands && !u.Listed);
  fresh (); mM.R[0x58 / 4] = 4; check ("LK request outstanding", UfsStart (&u) == UFS_E_BUSY && !u.Listed);
  fresh (); mM.R[0x144 / 4] = 0; check ("refclk requested", UfsStart (&u) == 0);
  fresh (); mM.R[0x144 / 4] = 0; mM.StuckRef = 1; check ("refclk stuck", UfsStart (&u) == UFS_E_REFCLK && !mM.Commands);
  fresh (); mM.R[0x22c8 / 4] = 3u << 28; mM.R[0x18 / 4] = 0x1001; check ("hibern8 exit", UfsStart (&u) == 0 && !mM.R[0x18 / 4]);
  fresh (); mM.Attention = 9; check ("never ready", UfsStart (&u) == UFS_E_READY);
  fresh (); mM.Hang = 1; check ("command timeout bounded", UfsStart (&u) == UFS_E_TIMEOUT && !(mM.R[0x60 / 4] & 1));
  fresh (); UfsStart (&u); mM.Fatal = 1; check ("fatal interrupt fails read", UfsRead (&u, 0, 1) == UFS_E_READ);
  return bad;
}
