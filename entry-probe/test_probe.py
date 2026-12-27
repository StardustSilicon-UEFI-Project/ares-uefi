"""Execute the final packed probe, offline, against synthetic MMIO."""
import argparse
import gzip
import hashlib
from pathlib import Path
import struct
import unicorn as u
from unicorn import arm64_const as a
from inject import inject, OFFSET, P03_FD

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BASE, DT, WDT = 0x40080000, 0x47c80000, 0x10007000
HZ = 13_000_000
TREE = (ROOT.parent/'ares-p0/runtime/boot.dtb').read_bytes()
PARK = bytes.fromhex('9f3f03d55f2003d5ffffff17')


def run(fd, blob=TREE, *, arg=DT, el=1, mode=1, clock='good', sctlr=0, load=BASE):
    cpu=u.Uc(u.UC_ARCH_ARM64,u.UC_MODE_ARM)
    cpu.mem_map(load,len(fd))
    cpu.mem_write(load,fd)
    cpu.mem_protect(load,len(fd),u.UC_PROT_READ|u.UC_PROT_EXEC)
    cpu.mem_protect(load+0x78000,0x7000,u.UC_PROT_READ|u.UC_PROT_WRITE)
    cpu.mem_map(DT,(len(blob)+4095)&~4095)
    cpu.mem_write(DT,blob)
    cpu.mem_protect(DT,(len(blob)+4095)&~4095,u.UC_PROT_READ)
    cpu.mem_map(WDT,4096)
    cpu.mem_write(WDT,struct.pack('<I',mode))
    cpu.reg_write(a.UC_ARM64_REG_PSTATE,0x3c0|(5 if el==1 else 9))
    cpu.reg_write(a.UC_ARM64_REG_X0,arg)
    t=0
    samples=0
    reads,writes=[],[]

    def regs(machine, reg, cp, _):
        nonlocal t,samples
        if (cp.op0,cp.op1,cp.crn,cp.crm,cp.op2)==(3,0 if el==1 else 4,1,0,0):
            machine.reg_write(reg,sctlr)
            return 1
        if (cp.op0,cp.op1,cp.crn,cp.crm)!=(3,3,14,0): return 0
        if cp.op2==0:
            value=0 if clock=='zero' else HZ
        elif cp.op2==2:
            value=t
            samples+=1
            if clock=='good': t+=HZ//16
            if clock=='jump': t+=HZ*3
            if clock=='back': t=(t+HZ//16) if samples<8 else 0
        else: return 0
        machine.reg_write(reg,value)
        return 1

    def mmio(_,op,addr,size,value,__):
        if op==u.UC_MEM_WRITE:
            writes.append((addr,size,value,t))
        else:
            reads.append((addr,size))

    park=load+OFFSET+fd[OFFSET:OFFSET+0x4000].index(PARK)+4
    cpu.hook_add(u.UC_HOOK_INSN,regs,aux1=a.UC_ARM64_INS_MRS)
    cpu.hook_add(u.UC_HOOK_MEM_READ|u.UC_HOOK_MEM_WRITE,mmio,begin=WDT,end=WDT+4095)
    cpu.hook_add(u.UC_HOOK_CODE,lambda m,*_:m.emu_stop(),begin=park,end=park)
    cpu.emu_start(load,load+len(fd),timeout=8_000_000,count=6_000_000)
    assert cpu.reg_read(a.UC_ARM64_REG_PC)==park,hex(cpu.reg_read(a.UC_ARM64_REG_PC))
    assert cpu.mem_read(DT,len(blob))==blob
    assert reads==[(WDT,4)]*len(reads) and all(w[:3]==(WDT+8,4,0x1971) for w in writes)
    return reads,writes


def parts(data):
    assert data[:8]==b'ANDROID!' and struct.unpack_from('<II',data,36)==(2048,2)
    pos, result=2048,[]
    digest=hashlib.sha1(usedforsecurity=False)
    for off in (8,16,24,1632,1648):
        length,=struct.unpack_from('<I',data,off)
        end=pos+length
        result.append(data[pos:end])
        digest.update(result[-1]); digest.update(data[off:off+4])
        pos=(end+2047)&~2047
        assert not any(data[end:pos])
    assert pos==len(data) and data[576:608]==digest.digest()+bytes(12)
    return result


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('image',type=Path)
    ap.add_argument('probe',type=Path)
    opt=ap.parse_args()
    original=(ROOT/'out/p03/boot-ares-uefi-p03.img').read_bytes()
    target=opt.image.read_bytes()
    ref, out=parts(original),parts(target)
    old,fd=map(gzip.decompress,(ref[0],out[0]))
    assert hashlib.sha256(old).hexdigest()==P03_FD and fd==inject(old,opt.probe.read_bytes())
    assert ref[1:]==out[1:] and target[:8]+target[12:576]+target[608:2048]==original[:8]+original[12:576]+original[608:2048]
    print('PASS Android v2 header, ID, ramdisk and DTB; code only at redirected entry and verified padding')
    for el in (1,2):
        reads,writes=run(fd,el=el)
        times=[w[3] for w in writes]
        assert len(reads)==len(times)==33 and times[-1]-times[0]==32*HZ-HZ//16
        assert all(abs(y-x-HZ)<=HZ//16 for x,y in zip(times,times[1:]))
        print(f'PASS EL{el}: exactly 33 reloads followed by WFE')
    for name,kw,expected_reads,expected_writes in (
      ('wrong FD base',{'load':BASE+0x100000},0,0),('missing x0',{'arg':0},0,0),
      ('wrong FDT address',{'arg':DT+8},0,0),('MMU',{'sctlr':1},0,0),('D-cache',{'sctlr':4},0,0),
      ('unknown SKU',{'blob':TREE.replace(b'sku=ares',b'sku=test')},0,0),
      ('wrong SoC',{'blob':TREE.replace(b'mediatek,MT6893',b'mediatek,MT6885')},0,0),
      ('wrong WDT compatibility',{'blob':TREE.replace(b'mt6893-wdt',b'mt6891-wdt')},0,0),
      ('wrong watchdog region',{'blob':TREE.replace(bytes.fromhex('00000000100070000000000000001000'),bytes.fromhex('00000000100090000000000000001000'))},0,0),
      ('invalid FDT length',{'blob':TREE[:4]+bytes.fromhex('ffffffff')+TREE[8:]},0,0),
      ('WDT off',{'mode':0},1,0),('floating WDT',{'mode':0xffffffff},1,0),
      ('zero frequency',{'clock':'zero'},0,0),('counter stalled',{'clock':'stalled'},0,0),
      ('counter jump',{'clock':'jump'},0,0),('counter goes backwards',{'clock':'back'},1,1),
    ):
        reads,writes=run(fd,**kw)
        assert (len(reads),len(writes))==(expected_reads,expected_writes),(name,reads,writes)
        print('PASS',name)
