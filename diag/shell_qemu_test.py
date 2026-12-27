"""Boot the shell-sim FD on QEMU virt in the ares memory window and capture the panel."""
import argparse, json, os, socket, struct, subprocess as sp, tempfile, time, zlib
from pathlib import Path

PREFIX = Path.home()/'Stardust-UEFI/cross/usr'
os.environ['LD_LIBRARY_PATH'] = str(PREFIX/'lib/x86_64-linux-gnu') + ':' + os.environ.get('LD_LIBRARY_PATH', '')
FB, PITCH, W, H = 0x77620000, 1088, 1080, 2400
KEYS, STATE = 0x79dff000, 0x400e0300


def png(path, raw, W=W, H=H, PITCH=PITCH):
    rows = bytearray()
    for y in range(H):
        r = raw[y*PITCH*4:y*PITCH*4 + W*4]
        out = bytearray(W*3)
        out[0::3], out[1::3], out[2::3] = r[2::4], r[1::4], r[0::4]
        rows += b'\0' + out
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(bytes(rows), 6)) + chunk(b'IEND', b''))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('fd', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--el', type=int, choices=(1, 2), default=2)
    ap.add_argument('--wait', type=int, default=30)
    ap.add_argument('--disk', type=Path, help='4K GPT image for the simulated UFS')
    ap.add_argument('--cpu', default='cortex-a57')
    ap.add_argument('--boot', action='store_true', help='also start bootaa64.efi')
    ap.add_argument('--touch', action='store_true', help='inject two fingers after Windows starts')
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix='ares-shell-'))
    p = sp.Popen([str(PREFIX/'bin/qemu-system-aarch64'), '-M',
                  'virt,gic-version=3,virtualization=' + ('on' if a.el == 2 else 'off'),
                  '-cpu', a.cpu, '-smp', '2', '-m', '7680' if a.disk else '2048', '-net', 'none', '-nodefaults', '-display', 'none',
                  '-serial', 'none', '-monitor', 'none', '-qmp', 'stdio', '-gdb', f'unix:{tmp}/gdb,server=on,wait=off',
                  '-kernel', str(a.fd)] +
                 (['-device', f'loader,file={a.disk},addr=0x1c0000000,force-raw=on'] if a.disk else []), stdin=sp.PIPE, stdout=sp.PIPE, text=True)

    def qmp(cmd, **kw):
        p.stdin.write(json.dumps({'execute': cmd, 'arguments': kw}) + '\n')
        p.stdin.flush()
        while True:
            line = p.stdout.readline()
            if not line:
                raise RuntimeError('QEMU exited')
            r = json.loads(line)
            if 'error' in r:
                raise RuntimeError(r['error'])
            if 'return' in r:
                return r['return']

    def mem(addr, size):
        f = tmp/'mem'
        qmp('pmemsave', val=addr, size=size, filename=str(f))
        return f.read_bytes()

    def poke(addr, value):
        s = socket.socket(socket.AF_UNIX)
        s.settimeout(10)
        s.connect(str(tmp/'gdb'))           # Attaching stops the guest.
        def packet(d):
            s.sendall(b'$%s#%02x' % (d, sum(d) & 255))
            buf = b''
            while b'#' not in buf[buf.find(b'$'):] or b'$' not in buf:
                buf += s.recv(4096)
            s.sendall(b'+')
            return buf[buf.index(b'$')+1:buf.index(b'#', buf.index(b'$'))]
        for d in (b'qqemu.PhyMemMode', b'Qqemu.PhyMemMode:1'):
            packet(d)
        r = packet(b'M%x,4:%s' % (addr, struct.pack('<I', value).hex().encode()))
        assert r == b'OK', r
        packet(b'Qqemu.PhyMemMode:0')
        s.close()
        qmp('cont')

    def shot(name):
        s = struct.unpack('<19I', mem(STATE, 76))
        gop = s[12] | s[13] << 32
        if gop:
            png(a.out/f'{name}-gop.png', mem(gop, 1200*540*4), 1200, 540, 1200)
        png(a.out/f'{name}.png', mem(FB, PITCH*H*4))
        pc = [l for l in qmp('human-monitor-command', **{'command-line': 'info registers'}).splitlines() if 'PC=' in l]
        print(name, dict(zip(('row', 'col', 'owned', 'panic', 'frames', 'status', 'timeouts', 'underruns', 'highfree', 'highmb', 'ufsstep', 'ufsdetail', 'goplow', 'gophigh', 'pumpret', 'pumpbeats', 'pumpctx', 'reserved', 'pumpfault'), s)), pc[0].strip()[:40], flush=True)
        return s

    def key(bit):
        poke(KEYS, bit); time.sleep(0.5); poke(KEYS, 0); time.sleep(0.5)

    try:
        json.loads(p.stdout.readline()); qmp('qmp_capabilities')
        time.sleep(6); shot('early')
        time.sleep(a.wait - 6); one = shot('boot')
        time.sleep(4); two = shot('refresh')
        key(1); shot('volup')
        key(2); time.sleep(3); three = shot('enter')
        ok = two[4] > one[4] and three[4] > two[4] and three[2] == 1 and not three[3]
        ok = ok and three[14] == 0 and three[15] > two[15] and three[16] == 1 and not three[18]
        if a.disk:
            ok = ok and three[9] == 2048 and three[10] == 0x10
            for name in ('map', 'ls'):
                key(1); key(2); time.sleep(6); shot(name)
            if a.boot:
                key(1); key(2)
                runs = []
                for i in range(8):
                    time.sleep(20); runs.append(shot(f'winload{i}'))
                last = runs[-1]
                if a.touch:
                    def fingers(*p):
                        for i in range(2):
                            poke(KEYS + 4 + 4*i, 1 << 31 | p[i][0] << 16 | p[i][1] if i < len(p) and p[i] else 0)
                        time.sleep(1)
                    fingers((600, 150)); shot('touch-one')
                    fingers((620, 170), (900, 350)); shot('touch-two')
                    fingers((700, 250), (1000, 400)); shot('touch-move')
                    fingers(None, (1000, 400)); shot('touch-lift')
                    fingers(); time.sleep(2); runs.append(shot('touch-end')); last = runs[-1]
                # Only the spare core can send frames after ExitBootServices.
                ok = ok and last[4] > runs[-2][4] and not last[18]
                ok = ok and not last[3] and last[10] == 0x10
        print('PASS refresh, no panic; check the pictures for the prompt' if ok else 'FAIL', f'EL{a.el}')
        return 0 if ok else 1
    finally:
        p.kill(); p.wait()


if __name__ == '__main__':
    raise SystemExit(main())
