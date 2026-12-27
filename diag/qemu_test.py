"""Test SEC vector delivery on QEMU TCG EL1/EL2; never run the injected copy on hardware."""
import argparse
import json
import os
from pathlib import Path
import re
import select
import signal
import struct
import subprocess as sp
import tempfile
import time
from ares_diag import trace_at

FD_ADDR = 0x40080000
DT_ADDR = 0x47c80000
HERE = Path(__file__).resolve().parent
TREE = HERE.parents[1] / 'ares-p0/runtime/boot.dtb'
PREFIX = Path.home()/'Stardust-UEFI/cross/usr'
QEMU = PREFIX/'bin/qemu-system-aarch64'
os.environ['LD_LIBRARY_PATH'] = str(PREFIX/'lib/x86_64-linux-gnu') + ':' + os.environ.get('LD_LIBRARY_PATH', '')
BOARD = b'''/dts-v1/;
/ { #address-cells = <2>; #size-cells = <2>;
    chosen {}; memory@40000000 {device_type="memory"; reg=<0 0x40000000 0 0x10000000>;}; };
'''


def qmp(proc, cmd, **kwargs):
    proc.stdin.write(json.dumps({'execute': cmd, 'arguments': kwargs}) + '\n')
    proc.stdin.flush()
    while True:
        reply = json.loads(proc.stdout.readline())
        if 'return' in reply:
            return reply['return']
        if 'error' in reply:
            raise RuntimeError(reply['error'])


def run(work, image, el, inject):
    fd = bytearray(image)
    marker = bytes.fromhex('490080d2491700f9')  # mark ST_RELOCATING
    if fd.count(marker) != 1:
        raise RuntimeError('missing or ambiguous stage marker')
    offset = fd.index(marker) + len(marker)
    if inject:
        # Force a synchronous exception before the stack is initialized.
        struct.pack_into('<I', fd, offset, 0xd4200000 | (0xa3 << 5))
    guest = work/'guest.fd'
    guest.write_bytes(fd)
    mode = 'on' if el == 2 else 'off'
    args = [str(QEMU), '-M', 'virt,virtualization='+mode, '-cpu', 'cortex-a57', '-m', '256',
            '-display', 'none', '-serial', 'none', '-net', 'none', '-nodefaults', '-monitor', 'none',
            '-S', '-qmp', 'stdio', '-dtb', str(work/'board.dtb'),
            '-device', f'loader,file={guest},addr={FD_ADDR:#x},force-raw=on',
            '-device', f'loader,file={TREE},addr={DT_ADDR:#x},force-raw=on',
            '-device', f'loader,file={work}/stub,addr=0x41000000,cpu-num=0,force-raw=on']
    with sp.Popen(args, stdin=sp.PIPE, stdout=sp.PIPE, text=True) as proc:
        try:
            signal.alarm(12)
            if 'QMP' not in json.loads(proc.stdout.readline()):
                raise RuntimeError('bad QMP greeting')
            qmp(proc, 'qmp_capabilities')
            qmp(proc, 'cont')
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                select.select([proc.stdout], [], [], 0.08)
                out = qmp(proc, 'human-monitor-command', **{'command-line':'xp /32gx 0x400e0000'})
                w = tuple(int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]{16}', out))
                if len(w) != 32:
                    raise RuntimeError('unexpected QEMU monitor format: ' + out[:110])
                if w[0] == 0x3147424453455241 and (w[28] or w[6] or w[5] == 10):
                    break
            else:
                raise RuntimeError('no terminal trace: ' + str(w))
            qmp(proc, 'stop')
            qmp(proc, 'quit')
            proc.wait(timeout=3)
        finally:
            signal.alarm(0)
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    if proc.returncode or w[1:5] != (256, FD_ADDR, DT_ADDR, el):
        raise AssertionError((proc.returncode, w))
    decoded = trace_at(struct.pack('<32Q', *w), 0)
    if not decoded or ('trap' in decoded) != inject:
        raise AssertionError(('analyzer mismatch', w))
    if inject:
        if (w[5:7] != (2,0) or w[28] != 0x2150415254535241 or w[21] not in (0,4)
                or w[22] != 0xf20000a3 or w[23] != FD_ADDR + offset or w[11] or w[16]):
            raise AssertionError(w)
        print(f'PASS EL{el} BRK vector={w[21]} ESR={w[22]:#x} ELR={w[23]:#x} ARSTRAP!')
    else:
        if (w[5:13] != (8,11,299096,299096,31,0x400e1000,0x214b4f424f484950,15)
                or w[13] != 2 or w[16] or w[28]):
            raise AssertionError(w)
        print(f'PASS EL{el} real FD + boot DT, PIHOBOK!, no real WDT ({w[14]:#x}), no kicks')


def main():
    def timeout(*_):
        raise TimeoutError('QEMU response timeout')
    signal.signal(signal.SIGALRM, timeout)
    ap = argparse.ArgumentParser()
    ap.add_argument('fd', type=Path)
    image = ap.parse_args().fd.read_bytes()
    with tempfile.TemporaryDirectory(prefix='ares-qemu-') as tmp:
        work = Path(tmp)
        # Keep the irrelevant virtual board DT small, away from the LK handoff.
        sp.run(['dtc', '-I', 'dts', '-O', 'dtb', '-o', str(work/'board.dtb'), '-'], input=BOARD, check=True)
        (work/'stub').write_bytes(struct.pack('<4I2Q', 0x58000080, 0x580000a1, 0xd61f0020,
                                               0xd503201f, DT_ADDR, FD_ADDR))
        for el in (1,2):
            for inject in (False, True):
                run(work, image, el, inject)


if __name__ == '__main__':
    main()
