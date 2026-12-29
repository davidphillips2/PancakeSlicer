#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix

.section .rodata
.p2align 6
.Llanes:
    .quad 0,1,2,3,4,5,6,7
.Linf:
    .quad 0x7ff0000000000000

.text
.p2align 5
.globl asmfill_hatch
.hidden asmfill_hatch
.type asmfill_hatch,@function
asmfill_hatch:
    vpbroadcastq zmm0, rdi
    vpbroadcastq zmm1, rsi
    vpmullq zmm1, zmm1, [rip+.Llanes]
    vpaddq zmm0, zmm0, zmm1
    vmovdqu64 [rdx], zmm0
    vzeroupper
    ret
.size asmfill_hatch,.-asmfill_hatch

.p2align 5
.globl asmfill_nearest
.hidden asmfill_nearest
.type asmfill_nearest,@function
asmfill_nearest:
    vmovdqa64 zmm0, [rip+.Llanes]
    kxnorw k1, k1, k1
    vpmovm2q zmm1, k1
    mov eax, 8
    vpbroadcastq zmm2, rax
    xor r9d, r9d
.Lqueries:
    vmovupd zmm3, [rdi+r9*8]
    vmovupd zmm4, [rsi+r9*8]
    vbroadcastsd zmm5, [rip+.Linf]
    vmovdqa64 zmm6, zmm1
    xor eax, eax
.p2align 4
.Lcandidates:
    cmp rax, r8
    je .Lskip
    vbroadcastsd zmm7, [rdi+rax*8]
    vbroadcastsd zmm8, [rsi+rax*8]
    vsubpd zmm7, zmm7, zmm3
    vsubpd zmm8, zmm8, zmm4
    vmulpd zmm7, zmm7, zmm7
    vmulpd zmm8, zmm8, zmm8
    vaddpd zmm7, zmm7, zmm8
    vpbroadcastq zmm9, rax
    vpxorq zmm10, zmm9, zmm0
    vpsrlq zmm10, zmm10, 1
    vptestmq k2, zmm10, zmm10
    vcmppd k3{k2}, zmm7, zmm5, 1
    vcmppd k4{k2}, zmm7, zmm5, 0
    vmovapd zmm5{k3}, zmm7
    vmovdqa64 zmm6{k3}, zmm9
    vmovdqa64 zmm6{k4}, zmm1
.Lskip:
    inc rax
    cmp rax, rcx
    jb .Lcandidates
    vmovdqu64 [rdx+r9*8], zmm6
    vpaddq zmm0, zmm0, zmm2
    add r9, 8
    cmp r9, rcx
    jb .Lqueries
    vzeroupper
    ret
.size asmfill_nearest,.-asmfill_nearest

.p2align 5
.globl asmfill_wave
.hidden asmfill_wave
.type asmfill_wave,@function
asmfill_wave:
    vbroadcastsd zmm0, xmm0
    vbroadcastsd zmm1, xmm1
    vpbroadcastq zmm2, rcx
    xor eax, eax
.Lwave:
    vaddpd zmm3, zmm0, [rdi+rax*8]
    vmulpd zmm3, zmm3, zmm1
    vcvttpd2qq zmm3, zmm3
    vpaddq zmm3, zmm3, zmm2
    vmovdqu64 [rsi+rax*8], zmm3
    add rax, 8
    cmp rax, rdx
    jb .Lwave
    vzeroupper
    ret
.size asmfill_wave,.-asmfill_wave

.p2align 5
.globl asmfill_intervals
.hidden asmfill_intervals
.type asmfill_intervals,@function
asmfill_intervals:
    vpbroadcastq zmm0, rcx
    vpbroadcastq zmm1, r8
    vmovdqa64 zmm2, [rip+.Llanes]
    mov eax, 8
    vpbroadcastq zmm3, rax
    xor ecx, ecx
    xor eax, eax
.Linterval:
    vpcmpq k1, zmm1, [rdi+rcx*8], 5
    vpcmpq k2{k1}, zmm0, [rsi+rcx*8], 2
    kortestw k2, k2
    jz .Lnext
    vpcompressq [r9+rax*8]{k2}, zmm2
    kmovw r8d, k2
    popcnt r8d, r8d
    add rax, r8
.Lnext:
    vpaddq zmm2, zmm2, zmm3
    add rcx, 8
    cmp rcx, rdx
    jb .Linterval
    vzeroupper
    ret
.size asmfill_intervals,.-asmfill_intervals

.p2align 5
.globl asmfill_crossings
.hidden asmfill_crossings
.type asmfill_crossings,@function
asmfill_crossings:
    vpbroadcastq zmm0, rdx
    vpbroadcastq zmm1, rcx
    vpbroadcastq zmm2, r8
    vpbroadcastq zmm3, r9
    vmovdqu64 zmm4, [rdi]
    vmovdqu64 zmm5, [rsi]
    vmovdqu64 zmm6, [rdi+8]
    vmovdqu64 zmm7, [rsi+8]
    vpsubq zmm4, zmm4, zmm0
    vpsubq zmm5, zmm5, zmm1
    vpsubq zmm6, zmm6, zmm0
    vpsubq zmm7, zmm7, zmm1
    vpmullq zmm4, zmm4, zmm3
    vpmullq zmm5, zmm5, zmm2
    vpmullq zmm6, zmm6, zmm3
    vpmullq zmm7, zmm7, zmm2
    vpsubq zmm4, zmm4, zmm5
    vpsubq zmm6, zmm6, zmm7
    vpxorq zmm7, zmm4, zmm6
    vpmovq2m k1, zmm7
    vptestnmq k2, zmm4, zmm4
    vptestnmq k3, zmm6, zmm6
    korw k1, k1, k2
    korw k1, k1, k3
    kmovw eax, k1
    vzeroupper
    ret
.size asmfill_crossings,.-asmfill_crossings

.section .note.GNU-stack,"",@progbits
#endif
