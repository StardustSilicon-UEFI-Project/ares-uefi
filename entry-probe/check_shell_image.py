import gzip, sys
from pathlib import Path
from test_chain import ROOT
from test_probe import parts
image, fd = (Path(p).read_bytes() for p in sys.argv[1:3])
ri = (ROOT/'out/entry-chain/boot-ares-entry-chain.img').read_bytes()
ref, out = parts(ri), parts(image)
assert gzip.decompress(out[0]) == fd and ref[1:] == out[1:]
assert image[:8]+image[12:576]+image[608:2048] == ri[:8]+ri[12:576]+ri[608:2048]
assert len(image) < 134217728 and b'ARES_SHELL_SIM' not in fd
print('PASS Android v2 segments and geometry; packed FD is the tested FD')
