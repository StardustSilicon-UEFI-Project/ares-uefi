"""Keep the P0.3 Image geometry and redirect its entry into verified FD padding."""
import argparse
import hashlib
from pathlib import Path
import struct

OFFSET = 0x70000
P03_FD = 'a5268383942f9640e10135f4e70b2ac62b063c2b2037428c22d3b9620ea2d628'


def inject(source, code, *, expected_sha256=P03_FD):
    if len(source) != 0x300000 or hashlib.sha256(source).hexdigest() != expected_sha256:
        raise ValueError('input is not the pinned 3 MiB FD')
    if len(code) < 64 or len(code) > 0x4000:
        raise ValueError('probe does not fit the code window')
    if source[OFFSET:0x80000] != b'\xff'*0x10000 or source[:8] != bytes.fromhex('01000010ffff0114'):
        raise ValueError('unexpected firmware entry or padding')
    fd = bytearray(source)
    struct.pack_into('<I', fd, 4, 0x14000000 | ((OFFSET-4)//4))
    fd[OFFSET:OFFSET+len(code)] = code
    return bytes(fd)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    for key in ('source', 'probe', 'out'):
        ap.add_argument(key, type=Path)
    ap.add_argument('--base-sha256', default=P03_FD,
                    help='pin an independently built variant; default is the released P0.3 FD')
    args = ap.parse_args()
    result = inject(args.source.read_bytes(), args.probe.read_bytes(), expected_sha256=args.base_sha256)
    with args.out.open('xb') as f:
        f.write(result)
    print(hashlib.sha256(result).hexdigest())
