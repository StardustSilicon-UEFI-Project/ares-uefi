"""Test the packed timing build through the verified 32 s entry chain and real SEC."""
import argparse
import gzip
import hashlib
from pathlib import Path
import struct

from unicorn import UC_HOOK_MEM_READ

from inject import inject, OFFSET
from test_chain import ChainDisplay, ROOT
from test_probe import parts, run as run_entry, TREE, BASE, DT, HZ
from sim_test import run, LOG, TRACE, WDT
from screen_test import CLEAR_FRAME, CLEAR_TE, OVL2, SPM, SUBMIT, word
from logo import original


class ChangedLayer(ChainDisplay):
    def __call__(self, cpu, fd):
        super().__call__(cpu, fd)
        pitch_reg = OVL2 + 0x44
        reads = 0

        def change(m, *_):
            nonlocal reads
            reads += 1
            if reads == 2:
                m.mem_write(pitch_reg, word(4096))

        cpu.hook_add(UC_HOOK_MEM_READ, change, begin=pitch_reg, end=pitch_reg)


def dt_guard_cases():
    """Mutate one property of the pinned offline fixture, not its structure."""
    assert hashlib.sha256(TREE).hexdigest() == 'f8c792652260190ca96075ce8433c77a7061313de4fa13c4c56aabf3be292ba1'
    dt, strings = struct.unpack_from('>II', TREE, 8)
    strings_size, dt_size = struct.unpack_from('>II', TREE, 32)
    props, stack = {}, []
    pos = dt
    while pos < dt + dt_size:
        token, = struct.unpack_from('>I', TREE, pos)
        pos += 4
        if token == 1:
            end = TREE.index(b'\0', pos, dt + dt_size)
            stack.append(TREE[pos:end].decode('ascii'))
            pos = (end + 4) & ~3
        elif token == 2:
            stack.pop()
        elif token == 3:
            length, nameoff = struct.unpack_from('>II', TREE, pos)
            name = TREE[strings+nameoff:TREE.index(b'\0', strings+nameoff, strings+strings_size)]
            props[('/'.join(stack) or '/', name.decode('ascii'))] = (pos + 4, pos + 8, length)
            pos = (pos + 8 + length + 3) & ~3
        elif token == 9:
            assert not stack and pos == dt + dt_size
            break
        else:
            assert token == 4, token

    def replace(node, prop, index, value):
        _, start, size = props[node, prop]
        assert 0 <= index <= size - len(value)
        start += index
        assert TREE[start:start+len(value)] != value
        return TREE[:start] + value + TREE[start+len(value):]

    def be32(n):
        return struct.pack('>I', n)

    panel = '/dsi@1400e000/panel1@0'
    assert (panel, 'status') not in props
    status_offset = TREE.index(b'\0status\0', strings, strings+strings_size) + 1 - strings
    name_offset = props[panel, 'reg'][0]  # Add a status property while keeping compatible intact.
    with_status = TREE[:name_offset] + be32(status_offset) + TREE[name_offset+4:]
    return (
        ('packed video base mismatch', replace('/chosen', 'atag,videolfb', 0, bytes.fromhex('00006477'))),
        ('packed panel identity mismatch', replace('/chosen', 'atag,videolfb', 20, b'X')),
        ('unexpected initrd base', replace('/chosen', 'linux,initrd-start', 0, be32(0x51200000))),
        ('initrd overlaps framebuffer', replace('/chosen', 'linux,initrd-end', 0, be32(0x77620004))),
        ('unexpected panel status property', with_status),
        ('VRAM reservation size mismatch', replace('/reserved-memory/mblock-19-framebuffer', 'reg', 12, be32(0x027df000))),
        ('DSI register range mismatch', replace('/dsi@1400e000', 'reg', 4, be32(0x1400f000))),
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for k in ('image', 'firmware', 'probe'):
        ap.add_argument(k, type=Path)
    opt = ap.parse_args()
    reference = (ROOT / 'out/entry-chain/boot-ares-entry-chain.img').read_bytes()
    image = opt.image.read_bytes()
    ref, out = parts(reference), parts(image)
    old, fd = map(gzip.decompress, (ref[0], out[0]))
    base = opt.firmware.read_bytes()
    code = opt.probe.read_bytes()
    assert fd == inject(base, code, expected_sha256=hashlib.sha256(base).hexdigest())
    assert fd[:64] == old[:64] and fd[OFFSET:0x80000] == old[OFFSET:0x80000]
    assert ref[1:] == out[1:]
    assert image[:8]+image[12:576]+image[608:2048] == reference[:8]+reference[12:576]+reference[608:2048]
    print('PASS Android v2 ID, segments and geometry; exact released entry stub')

    sent = [CLEAR_TE, CLEAR_FRAME, *SUBMIT]
    cases = (
        ('display DT mismatch', 1, 6, [], {}, TREE.replace(b'mblock-19-framebuffer', b'Xblock-19-framebuffer')),
        ('display power off', 3, 18, [], {'regs': {SPM+0x170: 0}}, TREE),
        ('surface changed', 5, 18, [], {}, TREE),
        ('no fresh TE', 8, 26, [CLEAR_TE], {'flow': 'no-te'}, TREE),
        ('stale status', 9, 34, [CLEAR_TE, CLEAR_FRAME], {'flow': 'stale-frame'}, TREE),
        ('no frame done', 11, 34, sent, {'flow': 'no-frame'}, TREE),
        ('busy with done', 11, 34, sent, {'flow': 'busy-done'}, TREE),
        ('underrun', 12, 34, sent, {'flow': 'underrun'}, TREE),
        ('frame done', 13, 42, sent, {}, TREE),
    )
    kick = (WDT+8, 4, 0x1971)
    for label, stage, sec, mmio, settings, tree in cases + tuple(
            (label, 1, 6, [], {}, tree) for label, tree in dt_guard_cases()):
        cls = ChangedLayer if stage == 5 else ChainDisplay
        display = cls(second=True, **settings)
        times = []
        words, writes, _, _ = run(fd, tree=tree, screen=display, wdt_ticks=times)
        assert writes == [kick]*33 + [(LOG+0x24, 4, TRACE), (LOG+0x28, 4, 4096)] + [kick]*(sec+1), writes
        assert len(times) == 34 + sec
        assert abs(times[32]-times[0]-32*HZ) <= HZ//1000
        assert abs(times[-1]-times[33]-sec*HZ) <= HZ//1000
        assert all(abs(b-a-HZ) <= HZ//1000 for a,b in zip(times[:32], times[1:33]))
        assert all(abs(b-a-HZ) <= HZ//1000 for a,b in zip(times[33:-1], times[34:]))
        assert display.handoff == (DT,BASE,0x1234,0xa987,0x40010000)
        assert words[5:7] == (10,0) and words[11] == 0x214b4f424f484950 and words[16] == sec+1
        assert display.stage == stage and display.writes == mmio, (display.stage, display.writes)
        assert display.timing_seconds == sec
        if stage == 1:
            assert not display.bus and display.data == display.canary
        if stage == 3:
            assert display.data == display.canary
        if stage == 13:
            assert display.image().tobytes() == original().tobytes()
        print(f'PASS {label}: SEC stage {stage}, 32+{sec} s, bounded MMIO')

    # Simulate an out-of-model clock failure after the probe handed off and
    # the SEC has already started kicking. A short wall-time result must not
    # imply the display didn't submit; it may already have completed a frame.
    for at_kick, fault in ((34, 'late'), (34, 'reverse'), (40, 'stall')):
        display = ChainDisplay(second=True)
        times = []
        words, writes, _, _ = run(fd, screen=display, wdt_ticks=times,
                                  fault_after_kick=(at_kick, fault))
        assert writes == [kick]*33 + [(LOG+0x24, 4, TRACE), (LOG+0x28, 4, 4096)] + [kick]*(at_kick-33)
        assert len(times) == at_kick and words[16] == at_kick-33
        assert words[5:7] == (9,12) and words[11] == 0x214b4f424f484950 and words[28] == 0
        assert display.stage == 13 and display.writes == sent and display.timing_seconds is None
        print(f'PASS SEC clock {fault} after reload {at_kick-33}: no further kicks, no repeat frame, no timing code')

    for kw in ({'mode': 0}, {'mode': 0xffffffff}, {'clock': 'zero'}, {'clock': 'stalled'},
               {'clock': 'jump'}, {'blob': TREE.replace(b'sku=ares', b'sku=test')}):
        _, writes = run_entry(fd, **kw)
        assert not writes
    print('PASS six entry guards park without reaching SEC or writing WDT')


if __name__ == '__main__':
    main()
