"""Run the actual packed ares code on Unicorn 2.1.4. No phone, no external I/O.

Run from anywhere: python sim_test.py path/to/firmware.fd [--image path/to/boot.img]
The captured runtime tree is never embedded into the boot image or test output.
"""
import argparse
import gzip
import hashlib
import struct
from pathlib import Path

from unicorn import (Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_INSN, UC_HOOK_CODE,
                     UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE, UC_PROT_READ)
from unicorn.arm64_const import (UC_ARM64_INS_MRS, UC_ARM64_REG_X0,
                                 UC_ARM64_REG_PC, UC_ARM64_REG_VBAR_EL1)
from ares_diag import trace_at

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BASE, DT, LOG, WDT = 0x40080000, 0x47c80000, 0x11df00, 0x10007000
TRACE = BASE + 0x60000
FREQ = 13_000_000  # Synthetic; the firmware reads CNTFRQ_EL0, never assumes this.
TREE = (ROOT.parent / 'ares-p0/runtime/boot.dtb').read_bytes()
PLAIN = (ROOT / 'work/base.dtb').read_bytes()


def check(test, what):
    if not test:
        raise AssertionError(what)


def run(fd, tree=TREE, *, arg=DT, mode=1, state='ready', clock='valid', legacy=False,
        screen=None, wdt_ticks=None, fault_after_kick=None):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(BASE, len(fd))
    cpu.mem_write(BASE, fd)
    cpu.mem_map(DT, (len(tree) + 4095) & ~4095)
    cpu.mem_write(DT, tree)
    cpu.mem_protect(DT, (len(tree) + 4095) & ~4095, UC_PROT_READ)
    cpu.reg_write(UC_ARM64_REG_X0, arg)
    if legacy:
        cpu.mem_map(0x40000000, 4096, UC_PROT_READ)
    cpu.mem_map(LOG & ~4095, 4096)
    cpu.mem_map(WDT, 4096)
    cpu.mem_write(WDT, struct.pack('<I', mode))
    if screen is not None:
        screen(cpu, fd)
    elif not legacy:
        cpu.mem_map(0x10006000, 4096, UC_PROT_READ)  # display power off
    sram = [0] * 64
    sram[0], sram[3], sram[4] = 0xabcd1234, 0x5678ef90, 5
    sram[5:7] = [0x7ffbf000, 0x40000]
    sram[13:15] = [0xcdab3412, 0x40000]
    if state == 'bad':
        sram[0] = 0
    if state == 'occupied':
        sram[9:11] = [0x50000000, 1024]
    if state == 'no-save':
        sram[4] = 1
    cpu.mem_write(LOG, struct.pack('<64I', *sram))
    writes, reads = [], []
    ticks = 0
    kicks = 0

    def memory(_, op, addr, size, value, __):
        nonlocal ticks, kicks, clock
        if screen is not None and (0x14000000 <= addr < 0x14118000 or 0x10006000 <= addr < WDT):
            screen.bus.append((op, addr, size, value))
            return
        if op == UC_MEM_WRITE:
            writes.append((addr, size, value))
            if addr == WDT + 8:
                kicks += 1
                if wdt_ticks is not None:
                    wdt_ticks.append(ticks)
                if fault_after_kick and fault_after_kick[0] == kicks:
                    fault = fault_after_kick[1]
                    if fault == 'late':
                        ticks += 5 * FREQ
                    elif fault == 'reverse':
                        ticks = 0
                    elif fault == 'stall':
                        clock = 'stall'
                    else:
                        raise ValueError(f'unknown test-only timer fault: {fault}')
        else:
            reads.append((addr, size))

    def mrs(machine, reg, cp, _):
        nonlocal ticks
        if (cp.crn, cp.crm, cp.op0, cp.op1) != (14, 0, 3, 3):
            return 0
        if cp.op2 == 0:  # CNTFRQ
            value = FREQ if clock != 'zero' else 0
        elif cp.op2 == 2:  # CNTVCT
            value = ticks
            if clock == 'valid':
                ticks += FREQ // (1000 if screen is not None else 8)
            elif clock == 'jump':
                ticks += 5 * FREQ
        else:
            return 0
        machine.reg_write(reg, value)
        return 1

    cpu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, memory, begin=1, end=BASE-1)
    cpu.hook_add(UC_HOOK_INSN, mrs, aux1=UC_ARM64_INS_MRS)
    if not legacy:
        # The instruction budget can land anywhere in dsb/wfe/b. Stop at WFE itself.
        halt = bytes.fromhex('9f3f03d55f2003d5feffff17')
        check(fd.count(halt) == 1, 'ambiguous park loop')
        park = BASE + fd.index(halt) + 4
        cpu.hook_add(UC_HOOK_CODE, lambda m, *args: m.emu_stop(), begin=park, end=park)
    try:
        cpu.emu_start(BASE, BASE + len(fd), timeout=20_000_000, count=50_000_000)
    except UcError as e:
        raise RuntimeError(f'PC={cpu.reg_read(UC_ARM64_REG_PC):#x}, {e}') from e
    full_record = bytes(cpu.mem_read(TRACE, 0x218))
    record = full_record[:256]
    check(cpu.mem_read(DT, len(tree)) == tree, 'loader input modified')
    check(trace_at(full_record, 0) is not None, 'analyzer rejected the actual diagnostic page')
    if legacy:
        check((0x40000000, 4) in reads and not writes, 'legacy debug probe missing')
        check(record[:8] == b'AARESP00' and record[48:56] == b'IPHOBOK!', 'legacy marker')
        return
    pc = cpu.reg_read(UC_ARM64_REG_PC)
    check(pc == park, f'did not park at WFE: {pc:#x}')
    vbar = cpu.reg_read(UC_ARM64_REG_VBAR_EL1)
    check(BASE + 0x80000 <= vbar < BASE + len(fd) and not vbar % 2048, 'VBAR')
    check(record[:8] == b'ARESDBG1' and record[8:16] == struct.pack('<Q', 256), 'record header')
    if screen is not None:
        screen.finish(cpu)
    else:
        check(not any(cpu.mem_read(TRACE + 256, 256)), 'unexpected saved GPRs')
    tail = {b'DSP5': 548, b'DSP6': 552}.get(full_record[0x208:0x20c], 536)
    check(not any(cpu.mem_read(TRACE + tail, 4096 - tail)), 'log tail not zero')
    check(all((LOG <= a <= LOG + 252 or a in (WDT,0x1000616c,0x10006170)) and n == 4 for a, n in reads), reads)
    words = struct.unpack('<32Q', record)
    check(words[2:5] == (BASE, arg, 1) and (screen is not None or words[28] == 0), words)
    if words[11]:
        check(record[88:96] == b'PIHOBOK!' and words[10] == BASE + 0x61000, 'bad HOB marker')
        hob = bytes(cpu.mem_read(BASE + 0x61000, 64))
        check(struct.unpack('<HHIII5QHHI', hob) == (1,56,0,9,0,BASE+0x70000,BASE+0x61000,
              BASE+0x70000,BASE+0x61040,BASE+0x61038,0xffff,8,0), 'HOB contents')
    if words[8]:
        copied = bytes(cpu.mem_read(BASE + 64, words[8]))
        check(copied == tree[:4] + struct.pack('>I', words[8]) + tree[8:words[8]], 'FDT changed')
    return words, writes, reads, record


def check_image(fd, path):
    baseline = (ROOT / 'BootShim/baseline/boot.img').read_bytes()
    image = path.read_bytes()
    check(hashlib.sha256(baseline).hexdigest() == 'a5e894ad99575c72466a8ba90ca5ad53245f7fa6f7ab61b37de9bcb17c177e31', 'wrong baseline')
    check(len(fd) == 0x300000 and fd[:64] == (ROOT/'out/QEMU_EFI.fd').read_bytes()[:64], 'Linux header')
    check(all(image[i] == baseline[i] for i in range(2048) if not (8 <= i < 12 or 576 <= i < 608)), 'v2 header')
    cursor = 2048
    parts = []
    digest = hashlib.sha1(usedforsecurity=False)
    for off in (8, 16, 24, 1632, 1648):
        size = int.from_bytes(image[off:off+4], 'little')
        end = cursor + size
        parts.append(image[cursor:end])
        digest.update(parts[-1] + image[off:off+4])
        cursor = (end + 2047) & ~2047
        check(not any(image[end:cursor]), 'padding')
    check(cursor == len(image) and len(image) < len(baseline), 'unexpected trailing data')
    check(digest.digest() + bytes(12) == image[576:608], 'boot id')
    check(gzip.decompress(parts[0]) == fd, 'wrong packed firmware')
    check(parts[1] == baseline[13647872:13647872+43659257], 'ramdisk differs')
    check(parts[4] == PLAIN == baseline[57307136:57307136+213187], 'OEM FDT differs')
    print('PASS boot v2 segments, padding, header, ID and SHA256', hashlib.sha256(image).hexdigest())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('fd', type=Path)
    ap.add_argument('--image', type=Path)
    args = ap.parse_args()
    fd = args.fd.read_bytes()
    if args.image:
        check_image(fd, args.image)
    check(hashlib.sha256(TREE).hexdigest() == 'f8c792652260190ca96075ce8433c77a7061313de4fa13c4c56aabf3be292ba1', 'runtime tree mismatch')
    run((ROOT / 'out/QEMU_EFI.fd').read_bytes(), legacy=True)
    print('PASS legacy probe + IPHOBOK!')
    changed = lambda offset, value: TREE[:offset] + struct.pack('>I', value) + TREE[offset+4:]
    padded = changed(4, 0x100000).ljust(0x100000, b'\0')
    tests = [
        ('runtime', {}, (10,0,6,13)),
        ('1 MiB padded', {'tree': padded}, (10,0,6,13)),
        ('base only', {'tree': PLAIN}, (6,9,0,0)),
        ('unknown SKU', {'tree': TREE.replace(b'sku=ares', b'sku=test')}, (6,9,0,0)),
        ('unknown SoC', {'tree': TREE.replace(b'mediatek,MT6893', b'mediatek,MT6885')}, (4,6,0,0)),
        ('different WDT', {'tree': TREE.replace(b'mt6893-wdt', b'mt6892-wdt')}, (6,10,0,0)),
        ('null x0', {'arg': 0}, (1,1,0,0)),
        ('misaligned x0', {'arg': DT + 1}, (1,1,0,0)),
        ('FD alias', {'arg': BASE}, (3,1,0,0)),
        ('bad header', {'tree': changed(0, 0)}, (3,3,0,0)),
        ('oversize', {'tree': changed(4, 0x200001)}, (3,4,0,0)),
        ('oversize live section', {'tree': changed(4, 0x61000)[:32] + struct.pack('>I', 0x20000) + TREE[36:]}, (3,4,0,0)),
        ('corrupt token', {'tree': changed(56, 0xffffffff)}, (3,5,0,0)),
        ('zero SRAM', {'state':'bad'}, (10,0,2,13)),
        ('save not requested', {'state':'no-save'}, (10,0,3,13)),
        ('klog occupied', {'state':'occupied'}, (10,0,4,13)),
        ('no log_store', {'tree': TREE.replace(b'\0log_store\0', b'\0nog_store\0')}, (10,0,1,13)),
        ('WDT off', {'mode':0}, (8,11,6,0)),
        ('all ones', {'mode':0xffffffff}, (8,11,6,0)),
        ('zero CNTFRQ', {'clock':'zero'}, (8,12,6,0)),
        ('counter jump', {'clock':'jump'}, (9,12,6,0)),
        ('counter stalled', {'clock':'stall'}, (9,12,6,0)),
    ]
    for name, params, expected in tests:
        words, writes, reads, _ = run(fd, **params)
        values = (words[5], words[6], words[13], words[16])
        check(values == expected, (name, values, expected, words))
        want = [(LOG + 0x24, 4, TRACE), (LOG + 0x28, 4, 4096)] if expected[2] == 6 else []
        want.extend([(WDT + 8, 4, 0x1971)] * expected[-1])
        check(writes == want, (name, writes))
        if expected[2] == 0 and name != 'different WDT':
            check(not reads, (name, reads))
        if expected[-1]:
            check(words[8:10] == (299096, 31) and words[17] == 12 * FREQ, name)
        print('PASS', name, 'stage/reason/log/kicks', *values)
    print('PASS', len(tests), 'SEC cases. Synthetic clock/SRAM/MMIO, not hardware.')


if __name__ == '__main__':
    main()
