"""Packed relaxed build: tolerate unknown LK state, keep the hard safety checks."""
import gzip
import hashlib
from pathlib import Path
import struct
import sys
from inject import inject, OFFSET
from test_chain import ChainDisplay, ROOT
from test_display_timing import ChangedLayer, dt_guard_cases
from test_probe import parts, run as run_entry, TREE, HZ
from sim_test import run, LOG, TRACE, WDT
from screen_test import CLEAR_FRAME, CLEAR_TE, DSI, FB, MMSYS, MUTEX, OVL2, SPM, SUBMIT
from logo import original

image, base, code = (Path(p).read_bytes() for p in sys.argv[1:4])
ref_image = (ROOT/'out/entry-chain/boot-ares-entry-chain.img').read_bytes()
ref, out = parts(ref_image), parts(image)
old, fd = map(gzip.decompress, (ref[0], out[0]))
assert fd == inject(base, code, expected_sha256=hashlib.sha256(base).hexdigest())
assert fd[OFFSET:0x80000] == old[OFFSET:0x80000] and ref[1:] == out[1:]
assert image[:8]+image[12:576]+image[608:2048] == ref_image[:8]+ref_image[12:576]+ref_image[608:2048]
print('PASS Android v2 segments, geometry, exact entry stub')

SENT, MOD = [CLEAR_TE, CLEAR_FRAME, *SUBMIT], 0x20000206
SIZE, VACT, MODR = DSI+0x38, DSI+0x2c, MUTEX+0x30
R = lambda **k: k
cases = [(n, 13, 70, SENT, R(regs=r), TREE) for n, r in (
    ('ideal LK state', {}), ('SIZE_CON 1080', {SIZE: 2400<<16 | 1080}),
    ('mutex without DSC0', {MODR: MOD & ~(1<<29)}), ('VACT_NL 0', {VACT: 0}),
    ('all three differ', {SIZE: 2400<<16 | 1080, MODR: MOD & ~(1<<29), VACT: 0}))]
cases += [(n, 14, 20, [], R(regs=r), TREE) for n, r in (
    ('power off', {SPM+0x170: 0}), ('DSI gate', {MMSYS+0x100: 1<<30}), ('RDMA gate', {MMSYS+0x110: 1<<8}))]
cases += [(n, 15, 30, [], R(regs=r), TREE) for n, r in (
    ('busy', {DSI+12: 1<<31}), ('video mode', {DSI+20: 1}), ('writeback', {MODR: MOD | 8}),
    ('not DSC packets', {DSI+0x1c: 1080}), ('no RDMA0', {MODR: MOD & ~4}))]
cases += [(n, 16, 40, [], R(regs=r), TREE) for n, r in (
    ('address below VRAM', {OVL2+0xf40: FB-4}), ('address past VRAM', {OVL2+0xf40: FB+0x27e0000-2400*4352+4}),
    ('bad pitch', {OVL2+0x44: 4096}))]
cases += [('surface changed', 5, 40, [], {}, TREE), ('no TE', 8, 50, [CLEAR_TE], R(flow='no-te'), TREE),
          ('stale status', 9, 60, [CLEAR_TE, CLEAR_FRAME], R(flow='stale-frame'), TREE),
          ('frame timeout', 11, 60, SENT, R(flow='no-frame'), TREE),
          ('underrun', 12, 60, SENT, R(flow='underrun'), TREE)]
cases += [(n, 1, 10, [], {}, t) for n, t in dt_guard_cases()]
kick = (WDT+8, 4, 0x1971)
for name, stage, sec, mmio, kw, tree in cases:
    seen = {}
    cls = ChangedLayer if stage == 5 else ChainDisplay
    class D(cls):
        def finish(self, cpu):
            super().finish(cpu)
            seen['lk'] = struct.unpack('<3I', cpu.mem_read(TRACE+0x218, 12))
    d, times = D(second=True, **kw), []
    w, writes, _, _ = run(fd, tree=tree, screen=d, wdt_ticks=times)
    assert writes == [kick]*33 + [(LOG+0x24,4,TRACE),(LOG+0x28,4,4096)] + [kick]*(sec+1), name
    assert abs(times[-1]-times[33]-sec*HZ) <= HZ//1000, name
    assert (d.stage, d.timing_seconds, d.writes) == (stage, sec, mmio), (name, d.stage, d.writes)
    if stage in (1, 14, 15, 16): assert d.data == d.canary, name
    if stage == 13:
        assert d.image().tobytes() == original().tobytes()
        assert seen['lk'] == tuple(d.settings[a] for a in (MODR, VACT, SIZE)), (name, seen)
    print(f'PASS {name}: stage {stage}, 32+{sec} s')
for at, fault in ((34,'late'), (34,'reverse'), (40,'stall')):
    d = ChainDisplay(second=True)
    w, writes, _, _ = run(fd, screen=d, fault_after_kick=(at, fault))
    assert writes.count(kick) == at and w[5:7] == (9,12) and d.writes == SENT and d.timing_seconds is None
    print('PASS clock', fault)
for kw in ({'mode':0}, {'clock':'zero'}, {'clock':'stalled'}, {'blob':TREE.replace(b'sku=ares',b'sku=test')}):
    assert not run_entry(fd, **kw)[1]
print('PASS entry guards')
