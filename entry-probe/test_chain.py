"""Run the packed chain into the real P0.3 SEC with simulated LK register state."""
import argparse
import gzip
from pathlib import Path
import sys
from unicorn import UC_HOOK_CODE
from unicorn import arm64_const as a

from inject import inject
from test_probe import parts, run as run_guard, TREE, HZ, BASE, DT

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'diag'))
from sim_test import run, WDT, LOG, TRACE
from screen_test import Display
from logo import original


class ChainDisplay(Display):
    def __call__(self,cpu,fd):
        super().__call__(cpu,fd)
        regs=(a.UC_ARM64_REG_X0,a.UC_ARM64_REG_X1,a.UC_ARM64_REG_X2,a.UC_ARM64_REG_X3,a.UC_ARM64_REG_SP)
        for reg,value in zip(regs[2:],(0x1234,0xa987,0x40010000)):
            cpu.reg_write(reg,value)
        target=BASE+0x80000

        def observe(m,*_):
            self.handoff=tuple(m.reg_read(reg) for reg in regs)

        cpu.hook_add(UC_HOOK_CODE,observe,begin=target,end=target)


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('image',type=Path)
    ap.add_argument('probe',type=Path)
    opt=ap.parse_args()
    src=(ROOT/'out/p03/boot-ares-uefi-p03.img').read_bytes()
    image=opt.image.read_bytes()
    ref,out=parts(src),parts(image)
    fd=gzip.decompress(out[0])
    assert (fd==inject(gzip.decompress(ref[0]),opt.probe.read_bytes()) and ref[1:]==out[1:]
            and image[:8]+image[12:576]+image[608:2048]==src[:8]+src[12:576]+src[608:2048])
    print('PASS packed chain Android v2 integrity; SEC and FV bytes exactly P0.3')
    kick=(WDT+8,4,0x1971)
    for flow in ('ok','no-te','no-frame'):
        d=ChainDisplay(flow=flow,second=True)
        times=[]
        w,writes,_,_=run(fd,screen=d,wdt_ticks=times)
        assert writes==[kick]*33+[(LOG+0x24,4,TRACE),(LOG+0x28,4,4096)]+[kick]*13,writes
        assert len(times)==46 and abs(times[32]-times[0]-32*HZ)<=HZ//1000
        assert abs(times[-1]-times[33]-12*HZ)<=HZ//1000
        assert d.handoff==(DT,BASE,0x1234,0xa987,0x40010000),d.handoff
        assert w[3]==DT and w[5:7]==(10,0) and w[11]==0x214b4f424f484950 and w[16]==13
        if flow=='ok':
            assert d.image().tobytes()==original().tobytes()
        else:
            assert d.stage=={'no-te':8,'no-frame':11}[flow]
        print(f'PASS EL1 {flow}: 32 s entry + restored registers/SP + SEC PHIT + {d.stage=} + 12 s SEC')
    for kw in ({'mode':0},{'clock':'zero'},{'clock':'stalled'},
               {'blob':TREE.replace(b'sku=ares',b'sku=test')}):
        _,writes=run_guard(fd,**kw)
        assert not writes
    print('PASS WDT off, missing/bad clock, wrong SKU: park without chaining into SEC')
