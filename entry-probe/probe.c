// ares entry-only test. No EDK II, display, log-store, reset or storage access.
#include <stdint.h>

typedef uint32_t U32;
typedef uint64_t U64;
typedef uint8_t Byte;
enum { ROOT=1, CHOSEN, WATCHDOG, OTHER };
enum { SOC=1, AC=2, SC=4, SKU=8, WCOMP=16, WREG=32, WSTATUS=64 };
enum { SECONDS=32, MAX_DT=2*1024*1024 };

static U32 be32(const Byte *p)
{
    return (U32)p[0]<<24 | (U32)p[1]<<16 | (U32)p[2]<<8 | p[3];
}

static int same(const Byte *a, U32 n, const char *b, U32 m)
{
    if (n != m) return 0;
    for (U32 i=0; i<n; ++i) if (a[i] != (Byte)b[i]) return 0;
    return 1;
}

#define EQ(a,n,s) same(a,n,s,sizeof(s)-1)
#define EQZ(a,n,s) same(a,n,s,sizeof(s))

static U32 term(const Byte *p, U32 n)
{
    for (U32 i=0; i<n; ++i) if (!p[i]) return i;
    return n;
}

static int ares_sku(const Byte *a, U32 n)
{
    static const char key[] = "androidboot.product.hardware.sku=";
    U32 start=0, seen=0;
    if (!n || n>16384 || term(a,n)!=n-1) return 0;
    for (U32 i=0; i<n; ++i) {
        if (a[i] && a[i]!=' ' && a[i]!='\t') continue;
        if (i-start >= sizeof(key)-1 && EQ(a+start,sizeof(key)-1,"androidboot.product.hardware.sku=")) {
            if (seen++ || !EQ(a+start,i-start,"androidboot.product.hardware.sku=ares")) return 0;
        }
        start=i+1;
    }
    return seen==1;
}

static int wdt_compatible(const Byte *a, U32 n)
{
    U32 result=0, i=0, size;
    while (i<n) {
        size=term(a+i,n-i);
        if (!size || size==n-i) return 0;
        if (EQ(a+i,size,"mediatek,mt6893-wdt")) result|=1;
        if (EQ(a+i,size,"mediatek,toprgu")) result|=2;
        i+=size+1;
    }
    return result==3;
}

static int ares_tree(const Byte *b)
{
    const U32 total=be32(b+4), tree=be32(b+8), strings=be32(b+12);
    const U32 slen=be32(b+32), tlen=be32(b+36);
    U32 depth=0, node=0, flags=0, nodes=0;
    if (be32(b)!=0xd00dfeed || be32(b+20)!=17 || total<40 || total>MAX_DT ||
        tree<40 || (tree|tlen)&3 || tree>strings || tlen>strings-tree ||
        strings>total || !slen || slen>total-strings) return 0;
    for (U32 i=0; i<tlen;) {
        U32 tag=be32(b+tree+i);
        i+=4;
        if (tag==1) {
            U32 k=term(b+tree+i,tlen-i);
            if (k==tlen-i || (depth==0 && (i!=4 || k)) || depth>=128) return 0;
            if (depth<=1) {
                const Byte *p=b+tree+i;
                node=depth==0 ? ROOT : EQ(p,k,"chosen") ? CHOSEN : EQ(p,k,"watchdog@10007000") ? WATCHDOG : OTHER;
                if (node!=OTHER && (nodes & (1U<<node))) return 0;
                nodes|=1U<<node;
            }
            ++depth;
            i+=(k+4)&~3U;
        } else if (tag==2) {
            if (!depth) return 0;
            --depth;
        } else if (tag==3) {
            if (!depth || tlen-i<8) return 0;
            const U32 n=be32(b+tree+i), o=be32(b+tree+i+4);
            i+=8;
            if (o>=slen || n>tlen-i) return 0;
            const Byte *key=b+strings+o, *val=b+tree+i;
            const U32 k=term(key,slen-o);
            if (k==slen-o) return 0;
            U32 flag=0;
            int pass=0;
            if (depth==1 && EQ(key,k,"compatible")) {
                flag=SOC; pass=EQZ(val,n,"mediatek,MT6893");
            } else if (depth==1 && EQ(key,k,"#address-cells")) {
                flag=AC; pass=n==4 && be32(val)==2;
            } else if (depth==1 && EQ(key,k,"#size-cells")) {
                flag=SC; pass=n==4 && be32(val)==2;
            } else if (depth==2 && node==CHOSEN && EQ(key,k,"bootargs")) {
                flag=SKU; pass=ares_sku(val,n);
            } else if (depth==2 && node==WATCHDOG && EQ(key,k,"compatible")) {
                flag=WCOMP; pass=wdt_compatible(val,n);
            } else if (depth==2 && node==WATCHDOG && EQ(key,k,"reg")) {
                flag=WREG; pass=n==16 && !be32(val) && be32(val+4)==0x10007000 &&
                    !be32(val+8) && be32(val+12)==0x1000;
            } else if (depth==2 && node==WATCHDOG && EQ(key,k,"status")) {
                flag=WSTATUS; pass=EQZ(val,n,"okay");
            }
            if (flag && (!pass || (flags & flag))) return 0;
            flags|=flag;
            i+=(n+3)&~3U;
        } else if (tag==9) {
            return !depth && i==tlen && (flags & 63)==63;
        } else if (tag!=4) return 0;
        if (i>tlen) return 0;
    }
    return 0;
}

static U64 counter(void)
{
    U64 value;
    __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(value) :: "memory");
    return value;
}

#ifdef ARES_PROBE_CHAIN
int ProbeRun(const Byte *dt)
#define PROBE_STOP return 0
#else
void ProbeRun(const Byte *dt)
#define PROBE_STOP return
#endif
{
    volatile U32 *const wdt=(volatile U32 *)(uintptr_t)0x10007000;
    U64 freq, now, elapsed, deadline, start, last;
    if (!ares_tree(dt)) { PROBE_STOP; }
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(freq));
    if (freq<1000000 || freq>1000000000) { PROBE_STOP; }

    start=last=counter();
    for (U32 step=0; step<=SECONDS; ++step) {
        U32 stalled=0;
        deadline=step ? step*freq : 1;
        do {
            now=counter();
            if (now<last || (now==last && ++stalled==65536)) { PROBE_STOP; }
            if (now!=last) stalled=0;
            last=now;
            elapsed=now-start;
        } while (elapsed<deadline);
        if (elapsed-deadline>freq/8) { PROBE_STOP; }
        const U32 mode=wdt[0];
        if (!(mode&1) || mode==UINT32_MAX) { PROBE_STOP; }
        wdt[2]=0x1971;
        __asm__ volatile ("dsb sy" ::: "memory");
    }
#ifdef ARES_PROBE_CHAIN
    return 1;
#endif
}
