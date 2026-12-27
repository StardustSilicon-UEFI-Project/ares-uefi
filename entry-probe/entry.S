// First instruction reached after the retained compressed Image header.
.section .probe_entry,"ax",%progbits
.global ProbeStart, ProbePark
ProbeStart:
    mov x9, #0x40080000
    cmp x1, x9
    b.ne ProbePark
    mov x9, #0x47c80000
    cmp x0, x9
    b.ne ProbePark
    mrs x9, CurrentEL
    cmp x9, #4
    b.eq 1f
    cmp x9, #8
    b.ne ProbePark
    mrs x9, sctlr_el2
    b 2f
1:  mrs x9, sctlr_el1
2:  tst x9, #1
    b.ne ProbePark
    tst x9, #4
    b.ne ProbePark
    msr daifset, #0xf
#ifdef ARES_PROBE_CHAIN
    mov x19, x0
    mov x20, x1
    mov x21, x2
    mov x22, x3
    mov x23, sp
#endif
    add x9, x1, #0x7f, lsl #12
    mov sp, x9
    bl ProbeRun
#ifdef ARES_PROBE_CHAIN
    // Continue only when the existing 32-second experiment has completed.
    cmp w0, #1
    b.ne ProbePark
    mov x0, x19
    mov x1, x20
    mov x2, x21
    mov x3, x22
    mov sp, x23
    // P0.3 originally branches here from FD+4, after ADR x1, .
    b ProbeStart+0x10000
#endif
ProbePark:
    dsb sy
3:  wfe
    b 3b
.section .note.GNU-stack,"",%progbits
