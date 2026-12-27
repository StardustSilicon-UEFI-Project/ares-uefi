"""Offline counterexamples: plausible LK states against the delivered timing image.

These register values are hypotheses from driver sources, NOT ares readbacks.
"""
import gzip
from test_chain import ChainDisplay, ROOT
from test_probe import parts
from sim_test import run
from screen_test import DSI, MUTEX

fd = gzip.decompress(parts((ROOT/'out/display-timing/boot-ares-display-timing.img').read_bytes())[0])
MOD = 0x20000206  # OVL0_2L + RDMA0 + DSI0 + DSC0, as in the existing model
for name, regs in (
    ('model baseline', {}),
    ('SIZE_CON width 1080 (legacy DSI_PS_Control)', {DSI+0x38: 2400 << 16 | 1080}),
    ('MUTEX without DSC0 bit 29', {MUTEX+0x30: MOD & ~(1 << 29)}),
    ('VACT_NL zero', {DSI+0x2c: 0}),
):
    d = ChainDisplay(second=True, regs=regs)
    w, *_ = run(fd, screen=d)
    print(f'{name}: stage={d.stage} SEC+{w[16]-1}s display_writes={len(d.writes)}')
