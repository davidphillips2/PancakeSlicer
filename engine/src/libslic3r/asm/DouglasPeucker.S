#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.balign 64
.x:
.quad 0,2,4,6,8,10,12,14
.y:
.quad 1,3,5,7,9,11,13,15
.idx:
.quad 1,2,3,4,5,6,7,8
.one:
.double 1.0
.step:
.quad 8
.text
.hidden pancake_furthest
.globl pancake_furthest
.type pancake_furthest,@function
.p2align 5
pancake_furthest:
    mov rax,rsi
    vxorpd xmm0,xmm0,xmm0
    sub rdx,rsi
    dec rdx
    jle .empty
    shl rsi,4
    add rdi,rsi
    mov rcx,rdx
    shl rcx,4
    vmovdqu xmm2,[rdi+rcx+16]
    vpsubq xmm2,xmm2,[rdi]
    vcvtqq2pd xmm3,xmm2
    vpbroadcastq zmm13,[rdi]
    vpbroadcastq zmm14,[rdi+8]
    vpbroadcastq zmm15,xmm2
    vpsrldq xmm2,xmm2,8
    vpbroadcastq zmm16,xmm2
    vbroadcastsd zmm10,xmm3
    vunpckhpd xmm4,xmm3,xmm3
    vbroadcastsd zmm11,xmm4
    vmulpd xmm4,xmm3,xmm3
    vunpckhpd xmm3,xmm4,xmm4
    vaddsd xmm3,xmm3,xmm4
    vbroadcastsd zmm12,xmm3
    vbroadcastsd zmm18,[rip+.one]
    vmaxpd zmm12,zmm12,zmm18
    vmovdqa64 zmm20,[rip+.x]
    vmovdqa64 zmm21,[rip+.y]
    vpbroadcastq zmm22,rax
    vpaddq zmm23,zmm22,[rip+.idx]
    vpbroadcastq zmm24,[rip+.step]
    vxorpd xmm25,xmm25,xmm25
    add rdi,16
    cmp rdx,8
    jb .tail
.p2align 5
.loop:
    vmovdqu64 zmm1,[rdi]
    vmovdqu64 zmm2,[rdi+64]
.calc:
    vmovdqa64 zmm3,zmm20
    vpermi2q zmm3,zmm1,zmm2
    vpermt2q zmm1,zmm21,zmm2
    vpsubq zmm3,zmm3,zmm13
    vpsubq zmm1,zmm1,zmm14
    vcvtqq2pd zmm4,zmm3
    vcvtqq2pd zmm5,zmm1
    vmulpd zmm6,zmm4,zmm10
    vmulpd zmm7,zmm5,zmm11
    vaddpd zmm6,zmm6,zmm7
    vdivpd zmm6,zmm6,zmm12
    vmaxpd zmm6,zmm6,zmm25
    vcmppd k2,zmm6,zmm18,29
    vmulpd zmm7,zmm6,zmm10
    vmulpd zmm6,zmm6,zmm11
    vsubpd zmm4,zmm4,zmm7
    vsubpd zmm5,zmm5,zmm6
    vpsubq zmm3,zmm3,zmm15
    vpsubq zmm1,zmm1,zmm16
    vcvtqq2pd zmm4{k2},zmm3
    vcvtqq2pd zmm5{k2},zmm1
    vmulpd zmm4,zmm4,zmm4
    vmulpd zmm5,zmm5,zmm5
    vaddpd zmm4,zmm4,zmm5
    vcmppd k1,zmm4,zmm0,30
    vmaxpd zmm0,zmm4,zmm0
    vmovdqa64 zmm22{k1},zmm23
    vpaddq zmm23,zmm23,zmm24
    add rdi,128
    sub rdx,8
    cmp rdx,8
    jge .loop
    test rdx,rdx
    jg .tail
    vshuff64x2 zmm1,zmm0,zmm0,0x4e
    vmaxpd zmm1,zmm1,zmm0
    vshuff64x2 zmm2,zmm1,zmm1,0xb1
    vmaxpd zmm1,zmm1,zmm2
    vpermilpd zmm2,zmm1,0x55
    vmaxpd zmm1,zmm1,zmm2
    vpcmpeqq k1,zmm1,zmm0
    vpternlogd zmm2,zmm2,zmm2,0xff
    vmovdqa64 zmm2{k1},zmm22
    vextracti64x4 ymm3,zmm2,1
    vpminuq ymm2,ymm2,ymm3
    vextracti128 xmm3,ymm2,1
    vpminuq xmm2,xmm2,xmm3
    vpsrldq xmm3,xmm2,8
    vpminuq xmm2,xmm2,xmm3
    vmovq rax,xmm2
    vmovapd xmm0,xmm1
    vzeroupper
.empty:
    ret
.tail:
    lea ecx,[rdx+rdx]
    mov r8d,65535
    bzhi ecx,r8d,ecx
    kmovw k1,ecx
    shr ecx,8
    kmovw k2,ecx
    vpunpcklqdq zmm1,zmm13,zmm14
    vmovdqa64 zmm2,zmm1
    vmovdqu64 zmm1{k1},[rdi]
    vmovdqu64 zmm2{k2},[rdi+64]
    jmp .calc
.size pancake_furthest,.-pancake_furthest
.section .note.GNU-stack,"",@progbits
#endif
