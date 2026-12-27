"""Exercise the real FD with synthetic LK display registers. No USB access."""
import argparse
import struct
from pathlib import Path
from PIL import Image
import unicorn.arm64_const as arm
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE
from sim_test import BASE, TRACE, TREE, run, check
from logo import original
from ares_diag import SCREEN, trace_at

SPM, MMSYS, MUTEX, DSI, OVL, OVL2 = 0x10006000,0x14116000,0x14117000,0x1400e000,0x14000000,0x14001000
FB, RECT = 0x77620000, 2400<<16 | 1080
START = FB + 2 * 0x9f6000  # LK scans out the third 4352-byte-pitch buffer.
INTSTA = DSI + 12
TE, DONE, UNDERRUN, BUSY = 4, 16, 4096, 1 << 31
CLEAR_TE = (INTSTA, 4, 0xffffffff ^ TE)
CLEAR_FRAME = (INTSTA, 4, 0xffffffff ^ (DONE | UNDERRUN))
SUBMIT = [(MUTEX+32, 4, 1), (MMSYS+0xf0, 4, 0x41), (DSI+512, 4, 0x002c3909),
          (DSI+96, 4, 1), (DSI, 4, 0), (DSI, 4, 1)]

def word(v): return struct.pack('<I',v)
def u64(cpu, addr): return int.from_bytes(cpu.mem_read(addr,8),'little')


class Display:
    def __init__(self, *, regs=None, pitch=4352, fmt=0x2000, trap=None, second=False, flow='ok'):
        self.bus = []
        self.flow = flow
        self.fmt, self.pitch, self.trap = fmt, pitch, trap
        self.layer = OVL2 if second else OVL
        self.settings = {SPM+0x16c:1<<20, SPM+0x170:1<<20, MUTEX+0x30:0x20000204 | (2 if second else 1),
                         DSI+0x10:2, DSI+0x2c:2400, DSI+0x1c:0x50438, DSI+0x38:2400<<16 | 360,
                         self.layer+0x0c:1, self.layer+0x20:RECT, self.layer+0x2c:1,
                         self.layer+0x30:fmt|0x1ff, self.layer+0x38:RECT, self.layer+0x44:pitch,
                         self.layer+0xc0:1, self.layer+0xf40:START, MMSYS+0xf0:0x40,
                         INTSTA:TE | DONE | UNDERRUN | 2}
        self.settings.update(regs or {})

    def __call__(self, cpu, fd):
        for a in (SPM,MMSYS,MUTEX,DSI,OVL,OVL2): cpu.mem_map(a,4096)
        for a,v in self.settings.items(): cpu.mem_write(a,word(v))
        latch, te_reads, frame_reads = self.settings[INTSTA], None, None

        def status(m, op, addr, size, value, _):
            nonlocal latch, te_reads, frame_reads
            check(size == 4, size)
            if op == UC_MEM_WRITE:
                if value == CLEAR_TE[2]: te_reads = 0
                if self.flow != 'stale-frame' or value != CLEAR_FRAME[2]:
                    latch &= value  # MediaTek status is W0C.
                return
            if te_reads is not None:
                te_reads += 1
                if te_reads == 3 and self.flow != 'no-te': latch |= TE
            if frame_reads is not None:
                frame_reads += 1
                if frame_reads == 1: latch |= BUSY
                if frame_reads == 2 and self.flow == 'busy-done': latch |= DONE
                if frame_reads == 3 and self.flow not in ('no-frame', 'busy-done'):
                    latch = (latch & ~BUSY) | (UNDERRUN if self.flow == 'underrun' else DONE)
            m.mem_write(addr, word(latch))

        def start(_m, _op, _addr, _size, value, _):
            nonlocal frame_reads
            if value == 1:
                check(te_reads is not None and te_reads >= 3 and latch & TE, 'start without fresh TE')
                check(not (latch & (DONE | UNDERRUN)), 'stale status not cleared')
                frame_reads = 0

        cpu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, status, begin=INTSTA, end=INTSTA)
        cpu.hook_add(UC_HOOK_MEM_WRITE, start, begin=DSI, end=DSI)
        self.canary = b'\xa5'*(2400*self.pitch + 8192)
        cpu.mem_map(START-4096,(len(self.canary)+4095)&~4095)
        cpu.mem_write(START-4096,self.canary)
        if self.trap:
            # Model architectural entry at the actual CNTFRQ read in Pulse().
            # Only enter the real vector, leaving all live frames untouched.
            ids = [getattr(arm,'UC_ARM64_REG_X'+str(i)) for i in range(31)]
            points = [i for i in range(0x81800,0x81800+int.from_bytes(fd[0x81770:0x81774],'little'),4)
                      if int.from_bytes(fd[i:i+4],'little') & ~31 == 0xd53be000]
            check(len(points)>=2,points)
            def inject(m,pc,*_):
                if hasattr(self, 'gprs'): return
                self.elr = pc
                reg = m.reg_read
                if self.trap == 'badfp': m.reg_write(ids[29], 0x77770000)
                if self.trap == 'cycle':
                    fp = reg(ids[29]); m.mem_write(fp,struct.pack('<Q',fp))
                self.gprs = tuple(reg(i) for i in ids)
                self.oldsp = reg(arm.UC_ARM64_REG_SP)
                m.reg_write(arm.UC_ARM64_REG_ELR_EL1,pc)
                m.reg_write(arm.UC_ARM64_REG_ESR_EL1,0xf20000a3)
                m.reg_write(arm.UC_ARM64_REG_FAR_EL1,0)
                m.reg_write(arm.UC_ARM64_REG_PC,reg(arm.UC_ARM64_REG_VBAR_EL1)+0x200)
            for p in points:
                cpu.hook_add(UC_HOOK_CODE,inject,begin=BASE+p,end=BASE+p)

    def finish(self,cpu):
        self.data = bytes(cpu.mem_read(START-4096,len(self.canary)))
        self.writes = [(a,n,v) for op,a,n,v in self.bus if op == UC_MEM_WRITE]
        self.state = u64(cpu,TRACE+0x200)
        tag, self.stage, self.status, self.address = struct.unpack('<4I',cpu.mem_read(TRACE+0x208,16))
        check(tag in ((0x33505344, 0x34505344, 0x35505344, 0x36505344) if self.stage else (0,)), 'display trace tag')
        rec = trace_at(bytes(cpu.mem_read(TRACE,0x218)),0)
        check(rec is not None and (not self.stage or rec['display']['state'] == SCREEN[self.stage]), 'display report')
        self.timing_seconds = rec.get('display', {}).get('timing_seconds')
        if self.trap:
            check(self.gprs == struct.unpack('<31Q',cpu.mem_read(TRACE+256,248)), 'register save')
            check(self.oldsp==u64(cpu,TRACE+0xd0) and self.elr==u64(cpu,TRACE+0xb8),'exception SP/ELR')
            fp=self.gprs[29]; self.frames=[]
            while 0x400f4000 <= self.oldsp <= fp <= 0x400ffff0 and not fp%16 and len(self.frames)<12:
                lr=u64(cpu,fp+8); new=u64(cpu,fp)
                check(0x40101804<=lr<0x40141800,hex(lr))
                self.frames.append(lr-4)
                if new<=fp: break
                fp=new

    def image(self):
        check(self.writes == [CLEAR_TE,CLEAR_FRAME,*SUBMIT],self.writes)
        check(self.stage == 13 and self.status == TE | DONE | 2 and self.address == START, 'frame status')
        check(self.state==1 and self.data[:4096]==self.data[-4096:]==b'\xa5'*4096,'frame bounds')
        data = self.data[4096:-4096]
        for y in range(2400):
            check(data[y*self.pitch+4320:(y+1)*self.pitch]==b'\xa5'*(self.pitch-4320),'stride padding')
        fmt = {0x2000:'BGRA',0x1002000:'RGBA',0x3000:'ABGR',0x1003000:'ARGB'}[self.fmt]
        im=Image.frombytes('RGBA',(1080,2400),data,'raw',fmt,self.pitch,1)
        check(im.getextrema()[3]==(255,255),'alpha')
        return im.convert('RGB')


def main():
    ap=argparse.ArgumentParser();ap.add_argument('fd',type=Path);ap.add_argument('out',type=Path)
    args=ap.parse_args();fd=args.fd.read_bytes();out=args.out;out.mkdir(exist_ok=True)
    check(fd[0x81738:0x8173c]==b'VZd\xaa' and fd[0x81760:0x81765]==b'.text','SEC TE layout')
    check(fd[0x81774:0x81778]==word(2048),'SEC raw pointer')
    expected=original().tobytes()
    for i,fmt in enumerate((0x2000,0x1002000,0x3000,0x1003000)):
        d=Display(fmt=fmt,second=i%2,pitch=4320 if i>1 else 4352)
        w,*_=run(fd,screen=d);im=d.image()
        check(w[5:7]==(10,0) and w[16]==13 and im.tobytes()==expected,'logo pixels or WDT')
        if not i: im.save(out/'success.png')
        print('PASS all pixels, alpha, red zones and padding',hex(fmt),d.pitch)
    d=Display();w,*_=run(fd,mode=0,screen=d);error=d.image()
    check(w[5:7]==(8,11) and not w[16] and not w[28],'WDT failure');error.save(out/'failed.png')
    print('PASS red failure, no fabricated exception')
    for trap in ('brk','badfp','cycle'):
        d=Display(trap=trap);w,*_=run(fd,screen=d);im=d.image()
        check(w[28]==0x2150415254535241 and w[22]==0xf20000a3 and w[21]==4,'trap record')
        print('TRAP',trap,'ELR',hex(d.elr),'callers',list(map(hex,d.frames)))
        if trap=='brk':
            check(len(d.frames)>=2,'no bounded chain');im.save(out/'exception.png')
        elif trap=='badfp': check(not d.frames,'invalid chain')
        else: check(len(d.frames)==1,'cycle')
        for j in range(12):
            y=58+(27+j)*48
            drawn=im.crop((146,y,530,y+28)).getbbox() is not None and im.crop((146,y,530,y+28)).getextrema()[0][1]==255
            check(drawn==(j<len(d.frames) or (not d.frames and j==0)),('backtrace row',j))
    for name,regs in [('power',{SPM+0x170:0}),('gate',{MMSYS+0x100:1<<30}),('writeback',{MUTEX+48:0x2000020d}),
        ('busy',{DSI+12:1<<31}),('video',{DSI+20:1}),('wrong dsc',{DSI+28:1080}),('pitch',{OVL+68:4096}),
        ('format',{OVL+48:0x1000}),('crop',{OVL+60:2}),('multi',{OVL+44:3}),('compressed',{OVL+36:16}),
        ('outside',{OVL+0xf40:FB+0x27e0000-2400*4352+4}),('underflow',{OVL+0xf40:FB-4})]:
        d=Display(regs=regs);w,*_=run(fd,screen=d)
        check(not d.writes and d.data==d.canary and w[16]==13 and d.state==2 and d.stage==3,name)
        print('PASS reject',name)
    for s in (b'k10_42_02_0a_dsc_cmd_lcm_drv',b'mblock-19-framebuffer',b'mediatek,disp_mutex0',b'sku=ares'):
        d=Display();run(fd,tree=TREE.replace(s,b'X'+s[1:]),screen=d)
        check(not d.bus and not d.state and d.data==d.canary,s)
        check(d.stage == (0 if s == b'sku=ares' else 1), d.stage)
        print('PASS no display access',s)
    for flow,stage,writes in [('no-te',8,[CLEAR_TE]),('stale-frame',9,[CLEAR_TE,CLEAR_FRAME]),
                              ('no-frame',11,[CLEAR_TE,CLEAR_FRAME,*SUBMIT]),
                              ('busy-done',11,[CLEAR_TE,CLEAR_FRAME,*SUBMIT]),
                              ('underrun',12,[CLEAR_TE,CLEAR_FRAME,*SUBMIT])]:
        d=Display(flow=flow); w,*_=run(fd,screen=d)
        check(d.stage==stage and d.state==2 and d.writes==writes and w[16]==13,
              (flow,d.stage,d.status,d.writes,w[16]))
        print('PASS',flow,'display step',d.stage,'INTSTA',hex(d.status),'WDT reloads',w[16])
    d=Display();run(fd,mode=0,clock='zero',screen=d)
    check(d.stage==6 and not d.writes and d.data==d.canary,'invalid timer must not draw or submit')
    print('PASS invalid clock')


if __name__=='__main__': main()
