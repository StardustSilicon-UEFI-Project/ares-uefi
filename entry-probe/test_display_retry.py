"""Packed retry build: unknown LK mutex state, lost first frames, bounded repeats."""
import gzip
import hashlib
from pathlib import Path
import sys
from unicorn import UC_HOOK_MEM_WRITE
from inject import inject, OFFSET
from test_chain import ChainDisplay, ROOT
from test_display_timing import dt_guard_cases
from test_probe import parts, run as run_entry, TREE, HZ
from sim_test import run, LOG, TRACE, WDT
from screen_test import CLEAR_FRAME, CLEAR_TE, DSI, FB, INTSTA, MMSYS, MUTEX, OVL2, SPM, SUBMIT
from logo import original
image, base, code = (Path(p).read_bytes() for p in sys.argv[1:4])
ri = (ROOT/'out/entry-chain/boot-ares-entry-chain.img').read_bytes()
ref, out = parts(ri), parts(image)
old, fd = map(gzip.decompress, (ref[0], out[0]))
assert fd == inject(base, code, expected_sha256=hashlib.sha256(base).hexdigest())
assert fd[OFFSET:0x80000] == old[OFFSET:0x80000] and ref[1:] == out[1:]
assert image[:8]+image[12:576]+image[608:2048] == ri[:8]+ri[12:576]+ri[608:2048]
print('PASS Android v2 segments, geometry, exact entry stub')

class Late(ChainDisplay):
    """No TE for the first three attempts, then a healthy panel."""
    def __call__(self, cpu, f):
        super().__call__(cpu, f)
        n = 0
        def hook(m, op, a, s, v, _):
            nonlocal n
            if v == CLEAR_TE[2]:
                n += 1
                if n == 4: self.flow = 'ok'
        cpu.hook_add(UC_HOOK_MEM_WRITE, hook, begin=INTSTA, end=INTSTA)

FRAME, MODR, MOD = [CLEAR_TE, CLEAR_FRAME, *SUBMIT], MUTEX+0x30, 0x20000206
C = ChainDisplay
cases = [(n, C, dict(regs=r), 13, 90, FRAME*90, TREE) for n, r in (
    ('ideal', {}), ('mutex extra members', {MODR: MOD | 0x0a000008}), ('mutex second word', {MUTEX+0x34: 1}),
    ('mutex SOF from DSI', {MUTEX+0x2c: 0x41}), ('DSI CON_CTRL bits', {DSI+0x10: 0x16}),
    ('DSI mode high bits', {DSI+0x14: 0x20000}),
    ('SIZE_CON/VACT/DSC0 differ', {DSI+0x38: 2400<<16 | 1080, DSI+0x2c: 0, MODR: MOD & ~(1<<29)}))]
cases += [('first three TE lost', Late, dict(flow='no-te'), 13, 90, [CLEAR_TE]*3 + FRAME*87, TREE),
    ('never TE', C, dict(flow='no-te'), 8, 60, [CLEAR_TE]*6, TREE),
    ('frame timeout', C, dict(flow='no-frame'), 11, 80, FRAME, TREE),
    ('underrun', C, dict(flow='underrun'), 12, 80, FRAME*6, TREE),
    ('timeout, empty mutex', C, dict(flow='no-frame', regs={MODR: 0}), 18, 70, FRAME, TREE)]
cases += [(n, C, dict(regs=r), st, sec, [], TREE) for n, r, st, sec in (
    ('power off', {SPM+0x170: 0}, 14, 20), ('DSI gate', {MMSYS+0x100: 1<<30}, 14, 20),
    ('busy', {INTSTA: 1<<31}, 17, 30), ('video mode', {DSI+0x14: 1}, 15, 40),
    ('not DSC packets', {DSI+0x1c: 1080}, 15, 40), ('below VRAM', {OVL2+0xf40: FB-4}, 16, 50),
    ('past VRAM', {OVL2+0xf40: FB+0x27e0000-2400*4352+4}, 16, 50))]
cases += [(n, C, {}, 1, 10, [], t) for n, t in dt_guard_cases()]
kick = (WDT+8, 4, 0x1971)
for name, cls, kw, stage, sec, mmio, tree in cases:
    d, times = cls(second=True, **kw), []
    w, writes, _, _ = run(fd, tree=tree, screen=d, wdt_ticks=times)
    assert writes == [kick]*33 + [(LOG+0x24,4,TRACE),(LOG+0x28,4,4096)] + [kick]*(sec+1), (name, len(writes), d.stage)
    assert abs(times[-1]-times[33]-sec*HZ) <= HZ//1000, name
    assert (d.stage, d.timing_seconds) == (stage, sec), (name, d.stage, d.timing_seconds)
    assert d.writes == mmio, (name, len(d.writes), d.writes[:12])
    if not mmio: assert d.data == d.canary, name
    if stage == 13:
        d.writes = FRAME  # image() checks one frame; the repeats were checked above
        assert d.image().tobytes() == original().tobytes(), name
    print(f'PASS {name}: stage {stage}, 32+{sec} s, {len(mmio)} display writes')
for kw in ({'mode':0}, {'clock':'zero'}, {'clock':'stalled'}, {'blob':TREE.replace(b'sku=ares',b'sku=test')}):
    assert not run_entry(fd, **kw)[1]
print('PASS entry guards')
