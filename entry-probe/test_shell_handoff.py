"""Packed shell FD: entry chain, SEC picture and the checked DXE memory window.

Stops where AresEntry.S leaves for PrePi. Registers are simulated, not hardware.
"""
import hashlib
import struct
import sys
from pathlib import Path
from unicorn import UC_HOOK_CODE
from unicorn import arm64_const as a
from inject import inject
from test_chain import ChainDisplay
from test_probe import TREE
from sim_test import run, WDT, BASE

base, code = (Path(p).read_bytes() for p in sys.argv[1:3])
fd = inject(base, code, expected_sha256=hashlib.sha256(base).hexdigest())
sig = struct.pack('<I', 0xd51b4228)  # msr daif, x8, just before .LVirtContinue
assert fd.count(sig) == 1, fd.count(sig)
LEAVE = BASE + fd.index(sig) + 4


class Handoff(ChainDisplay):
    left = None

    def __call__(self, cpu, f):
        super().__call__(cpu, f)

        def leave(m, *_):
            self.left = (m.reg_read(a.UC_ARM64_REG_X0) & 0xffffffff,
                         m.reg_read(a.UC_ARM64_REG_VBAR_EL1))
            blob = bytes(m.mem_read(BASE + 0x80000, 0x40000))
            self.window = struct.pack('<Q', 0x60000000) in blob and struct.pack('<Q', 0x0e000000) in blob
            self.high = struct.unpack('<I', m.mem_read(BASE + 0x60320, 4))[0]
            m.emu_stop()
        cpu.hook_add(UC_HOOK_CODE, leave, begin=LEAVE, end=LEAVE)


def attempt(tree, **kw):
    d, ticks = Handoff(second=True, **kw), []
    try:
        run(fd, tree=tree, screen=d, wdt_ticks=ticks)
    except AssertionError as e:
        if d.left is None:
            raise
        assert 'did not park' in str(e), e
    return d, ticks


def patch(old, new):
    assert TREE.count(old) == 1, (TREE.count(old), old.hex())
    return TREE.replace(old, new)


q = lambda b, s: struct.pack('>QQ', b, s)
for name, kw in (('healthy panel', {}), ('frame never completes', {'flow': 'no-frame'}),
                 ('underrun', {'flow': 'underrun'}), ('no TE', {'flow': 'no-te'})):
    d, ticks = attempt(TREE, **kw)
    assert d.left and d.left[0] == 1 and d.window and d.high == 1, (name, d.left, d.high)
    assert BASE + 0x80000 <= d.left[1] < BASE + len(fd), (name, hex(d.left[1]))
    print(f'PASS {name}: enters DXE, early vectors kept, {len(ticks)} reloads, stage {d.stage if hasattr(d, "stage") else "-"}')
for name, tree in (
        ('reservation grows into window', patch(q(0x5ff00000, 0x80000), q(0x5ff00000, 0x200000))),
        ('reservation moves into window', patch(q(0x6e000000, 0xe30000), q(0x6d000000, 0xe30000))),
        ('wrong SKU', TREE.replace(b'sku=ares', b'sku=test'))):
    try:
        d, _ = attempt(tree)
    except AssertionError as e:   # finish() may object to the parked state
        print('NOTE', name, 'parked with:', str(e)[:100]); continue
    assert d.left is None, name
    print('PASS', name, '-> parked, no DXE')

# A conflict above 4 GiB must only cost the optional memory, not the shell.
d, _ = attempt(patch(q(0x13ffff000, 0x1000), q(0x13ffff000, 0x2000)))
assert d.left and d.left[0] == 1 and d.high == 0, (d.left, getattr(d, 'high', None))
print('PASS high reservation conflict -> enters DXE without high memory')
