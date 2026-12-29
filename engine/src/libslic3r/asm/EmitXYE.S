#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.balign 64
.Lscale:
    .double 1000,1000,100000,0
.Lhalf:
    .double 0.5
.Ldiv1000:
    .quad 4503599627371
.Lminus1000:
    .quad -1000
.Lbound:
    .double 999999.5
.balign 64
.Lperm:
    .word 0,0,0,0,0,0,0,0,32,32,32,0,0,4,4,4
    .word 0,36,36,36,0,0,8,0,8,8,40,40,40,0,0,0
.Llo:
    .word 0,0,0,0,1,656,6554,0,1,656,6554,0,0,1,656,6554
    .word 0,1,656,6554,0,0,1,0,656,6554,1,656,6554,0,0,0
.Lhi:
    .word 0,0,0,0,656,10,10,0,656,10,10,0,0,656,10,10
    .word 0,656,10,10,0,0,656,0,10,10,656,10,10,0,0,0
.Ltemplate:
    .ascii "G1 X000.000 Y000.000 E0.00000\n\0\0"

.macro masks shift, dot
    .set bits,0
    .rept 128
        .set start,0
        .rept \dot
            .if ((bits >> start) & 1) == 0
                .set start,start+1
            .endif
        .endr
        .set stop,7
        .rept 6-\dot
            .if ((bits >> (stop-1)) & 1) == 0
                .set stop,stop-1
            .endif
        .endr
        .if stop == \dot+1
            .set stop,\dot
            .if start == stop
                .set start,start-1
            .endif
        .endif
        .long ((1 << stop) - (1 << start)) << \shift
        .set bits,bits+1
    .endr
.endm

.balign 64
.Lxy:
    masks 4,3
.Le:
    masks 22,1

.text
.globl pancake_emit_xye
.hidden pancake_emit_xye
.type pancake_emit_xye,@function
.p2align 5
pancake_emit_xye:
    vunpcklpd xmm0,xmm0,xmm1
    vmovq xmm2,xmm2
    vinsertf128 ymm0,ymm0,xmm2,1
    vmulpd ymm2,ymm0,[rip+.Lscale]
    vpcmpuq k3,ymm2,[rip+.Lbound]{1to4},5
    kortestw k3,k3
    jnz .Lslow
    vbroadcastsd zmm3,[rip+.Lhalf]
    vaddpd zmm3,zmm2,zmm3,{rd-sae}
    vcvttpd2qq zmm0,zmm3
    vpxord zmm5,zmm5,zmm5
    vpmadd52huq zmm5,zmm0,[rip+.Ldiv1000]{1to8}
    vpmadd52luq zmm0,zmm5,[rip+.Lminus1000]{1to8}
    vmovdqa64 zmm4,[rip+.Lperm]
    vpermt2w zmm5,zmm4,zmm0
    vpmullw zmm5,zmm5,[rip+.Llo]
    vpmulhuw zmm5,zmm5,[rip+.Lhi]
    vpmovwb ymm5,zmm5
    vptestmb k2,ymm5,ymm5
    vpaddb ymm5,ymm5,[rip+.Ltemplate]
    kmovd eax,k2
    lea rsi,[rip+.Lxy]
    lea r8,[rip+.Le]
    shr eax,4
    movzx ecx,ah
    movzx edx,al
    shr eax,18
    shr ecx,1
    mov ecx,[rsi+rcx*4]
    shl ecx,9
    or ecx,[r8+rax*4]
    or ecx,[rsi+rdx*4]
    or ecx,(3<<2)|(3<<11)|(3<<20)
    kmovd k2,ecx
    vpcompressb [rdi]{k2},ymm5
    popcnt eax,ecx
    add rax,rdi
    vzeroupper
    ret
.Lslow:
    xor eax,eax
    vzeroupper
    ret
.size pancake_emit_xye,.-pancake_emit_xye
.section .note.GNU-stack,"",@progbits
#endif
