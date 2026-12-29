#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.balign 64
.x0:
.quad 0,3,6,9,12,15,0,0
.x1:
.quad 0,1,2,3,4,5,10,13
.y0:
.quad 1,4,7,10,13,0,0,0
.y1:
.quad 0,1,2,3,4,8,11,14
.z0:
.quad 2,5,8,11,14,0,0,0
.z1:
.quad 0,1,2,3,4,9,12,15
.fill0:
.quad 0,1,2,0,1,2,0,1
.fill1:
.quad 2,0,1,2,0,1,2,0
.fill2:
.quad 1,2,0,1,2,0,1,2
.idx:
.quad 1,2,3,4,5,6,7,8
.one:
.double 1.0
.step:
.quad 8
.text
.hidden pancake_furthest3
.globl pancake_furthest3
.type pancake_furthest3,@function
.p2align 5
pancake_furthest3:
    mov rax,rsi
    vxorpd xmm0,xmm0,xmm0
    sub rdx,rsi
    dec rdx
    jle .empty
    lea rsi,[rsi+rsi*2]
    lea rdi,[rdi+rsi*8]
    lea rcx,[rdx+rdx*2]
    vpbroadcastq zmm13,[rdi]
    vpbroadcastq zmm14,[rdi+8]
    vpbroadcastq zmm15,[rdi+16]
    vpbroadcastq zmm16,[rdi+rcx*8+24]
    vpbroadcastq zmm17,[rdi+rcx*8+32]
    vpbroadcastq zmm19,[rdi+rcx*8+40]
    vpsubq zmm16,zmm16,zmm13
    vpsubq zmm17,zmm17,zmm14
    vpsubq zmm19,zmm19,zmm15
    vcvtqq2pd zmm10,zmm16
    vcvtqq2pd zmm11,zmm17
    vcvtqq2pd zmm12,zmm19
    vmulpd zmm1,zmm10,zmm10
    vmulpd zmm2,zmm11,zmm11
    vmulpd zmm3,zmm12,zmm12
    vaddpd zmm1,zmm1,zmm2
    vaddpd zmm1,zmm1,zmm3
    vbroadcastsd zmm18,[rip+.one]
    vmaxpd zmm9,zmm1,zmm18
    vpbroadcastq zmm22,rax
    vpaddq zmm23,zmm22,[rip+.idx]
    vpbroadcastq zmm24,[rip+.step]
    vxorpd xmm25,xmm25,xmm25
    vmovdqa64 zmm26,[rip+.x0]
    vmovdqa64 zmm27,[rip+.x1]
    vmovdqa64 zmm28,[rip+.y0]
    vmovdqa64 zmm29,[rip+.y1]
    vmovdqa64 zmm30,[rip+.z0]
    vmovdqa64 zmm31,[rip+.z1]
    add rdi,24
    cmp rdx,8
    jb .tail
.p2align 5
.loop:
    vmovdqu64 zmm1,[rdi]
    vmovdqu64 zmm2,[rdi+64]
    vmovdqu64 zmm3,[rdi+128]
.calc:
    vmovdqa64 zmm4,zmm26
    vmovdqa64 zmm5,zmm28
    vpermi2q zmm4,zmm1,zmm2
    vpermi2q zmm5,zmm1,zmm2
    vpermt2q zmm1,zmm30,zmm2
    vpermt2q zmm4,zmm27,zmm3
    vpermt2q zmm5,zmm29,zmm3
    vpermt2q zmm1,zmm31,zmm3
    vpsubq zmm4,zmm4,zmm13
    vpsubq zmm5,zmm5,zmm14
    vpsubq zmm6,zmm1,zmm15
    vcvtqq2pd zmm1,zmm4
    vcvtqq2pd zmm2,zmm5
    vcvtqq2pd zmm3,zmm6
    vmulpd zmm7,zmm1,zmm10
    vmulpd zmm8,zmm2,zmm11
    vmulpd zmm20,zmm3,zmm12
    vaddpd zmm7,zmm7,zmm8
    vaddpd zmm7,zmm7,zmm20
    vdivpd zmm7,zmm7,zmm9
    vmaxpd zmm7,zmm7,zmm25
    vcmppd k2,zmm7,zmm18,29
    vmulpd zmm8,zmm7,zmm10
    vmulpd zmm20,zmm7,zmm11
    vmulpd zmm7,zmm7,zmm12
    vsubpd zmm1,zmm1,zmm8
    vsubpd zmm2,zmm2,zmm20
    vsubpd zmm3,zmm3,zmm7
    vpsubq zmm4,zmm4,zmm16
    vpsubq zmm5,zmm5,zmm17
    vpsubq zmm6,zmm6,zmm19
    vcvtqq2pd zmm1{k2},zmm4
    vcvtqq2pd zmm2{k2},zmm5
    vcvtqq2pd zmm3{k2},zmm6
    vmulpd zmm1,zmm1,zmm1
    vmulpd zmm2,zmm2,zmm2
    vmulpd zmm3,zmm3,zmm3
    vaddpd zmm1,zmm1,zmm2
    vaddpd zmm1,zmm1,zmm3
    vcmppd k1,zmm1,zmm0,30
    vmaxpd zmm0,zmm1,zmm0
    vmovdqa64 zmm22{k1},zmm23
    vpaddq zmm23,zmm23,zmm24
    add rdi,192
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
    lea ecx,[rdx+rdx*2]
    mov r8d,0xffffff
    bzhi ecx,r8d,ecx
    kmovw k1,ecx
    shr ecx,8
    kmovw k2,ecx
    shr ecx,8
    kmovw k3,ecx
    vpunpcklqdq zmm4,zmm13,zmm14
    vinserti32x4 zmm4,zmm4,xmm15,1
    vmovdqa64 zmm1,[rip+.fill0]
    vmovdqa64 zmm2,[rip+.fill1]
    vmovdqa64 zmm3,[rip+.fill2]
    vpermq zmm1,zmm1,zmm4
    vpermq zmm2,zmm2,zmm4
    vpermq zmm3,zmm3,zmm4
    vmovdqu64 zmm1{k1},[rdi]
    vmovdqu64 zmm2{k2},[rdi+64]
    vmovdqu64 zmm3{k3},[rdi+128]
    jmp .calc
.size pancake_furthest3,.-pancake_furthest3
.section .note.GNU-stack,"",@progbits
#endif
