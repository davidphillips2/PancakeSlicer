#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.p2align 6
.Lxy:
    .quad 0,4,8,12,1,5,9,13
.Lw:
    .quad 2,6,10,14,2,6,10,14
.Lgrow:
    .float 1.9
.text

.globl pancake_pack_line
.hidden pancake_pack_line
.type pancake_pack_line,@function
.p2align 5
pancake_pack_line:
    push rbp
    mov rbp,rsp
    and rsp,-64
    sub rsp,256
    mov r10,[rbp+16]
    vmovdqa64 zmm16,[rip+.Lxy]
    vmovdqa64 zmm17,[rip+.Lw]
    vpxord zmm18,zmm18,zmm18
.p2align 5
.Lpack:
    cmp rsi,8
    jb .Lpartial
.Lfull:
    vmovdqu64 zmm0,[rdi]
    vmovdqu64 zmm1,[rdi+64]
    vmovdqu64 zmm2,[rdi+128]
    vmovdqu64 zmm3,[rdi+192]
    vmovdqa64 zmm4,zmm16
    vpermi2q zmm4,zmm0,zmm1
    vmovdqa64 zmm5,zmm16
    vpermi2q zmm5,zmm2,zmm3
    vpermt2q zmm0,zmm17,zmm1
    vpermt2q zmm2,zmm17,zmm3
    vshufi64x2 zmm6,zmm4,zmm5,0x44
    vshufi64x2 zmm7,zmm4,zmm5,0xee
    vinserti64x4 zmm0,zmm0,ymm2,1
    vpmaxsq zmm18,zmm18,zmm0
    vpmovqd [r8],zmm0
    vcvtqq2pd zmm6,zmm6
    vcvtqq2pd zmm7,zmm7
    vmovupd [rdx],zmm6
    vmovupd [rcx],zmm7
    vextractf64x4 ymm8,zmm6,1
    vextractf64x4 ymm9,zmm7,1
    vminpd ymm10,ymm6,ymm8
    vmaxpd ymm11,ymm6,ymm8
    vminpd ymm12,ymm7,ymm9
    vmaxpd ymm13,ymm7,ymm9
    vunpcklpd ymm4,ymm10,ymm12
    vunpckhpd ymm5,ymm10,ymm12
    vminpd ymm4,ymm4,ymm5
    vunpcklpd ymm14,ymm11,ymm13
    vunpckhpd ymm15,ymm11,ymm13
    vmaxpd ymm14,ymm14,ymm15
    vextractf128 xmm5,ymm4,1
    vextractf128 xmm15,ymm14,1
    vminpd xmm4,xmm4,xmm5
    vmaxpd xmm14,xmm14,xmm15
    vmovlpd [r9],xmm4
    vmovhpd [r9+r10],xmm4
    vmovlpd [r9+r10*2],xmm14
    lea rax,[r9+r10*2]
    vmovhpd [rax+r10],xmm14
    add rdi,256
    add rdx,64
    add rcx,64
    add r8,32
    add r9,8
    sub rsi,8
    ja .Lpack
    vextracti64x4 ymm0,zmm18,1
    vpmaxsq ymm0,ymm0,ymm18
    vextracti128 xmm1,ymm0,1
    vpmaxsq xmm0,xmm0,xmm1
    vpunpckhqdq xmm1,xmm0,xmm0
    vpmaxsq xmm0,xmm0,xmm1
    vmovq rax,xmm0
    vzeroupper
    mov rsp,rbp
    pop rbp
    ret
.Lpartial:
    xor eax,eax
.Lcopy:
    vmovdqu ymm0,[rdi]
    vmovdqa [rsp+rax],ymm0
    cmp rsi,1
    jbe .Lrepeat
    dec rsi
    add rdi,32
.Lrepeat:
    add eax,32
    cmp eax,256
    jb .Lcopy
    mov rdi,rsp
    mov esi,8
    jmp .Lfull
.size pancake_pack_line,.-pancake_pack_line

.globl pancake_lines_near
.hidden pancake_lines_near
.type pancake_lines_near,@function
.p2align 5
pancake_lines_near:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov r8,[rdx]
    mov r9,[rdx+8]
    mov r10,[rdx+16]
    mov r11,[rdx+24]
    mov rbp,[rdx+32]
    shl rbp,3
    vbroadcastsd zmm30,xmm0
    vbroadcastss ymm31,[rip+.Lgrow]
    vpxord ymm29,ymm29,ymm29
    mov rbx,[rsi+8]
    mov rsi,[rsi]
    lea r12,[r11+rsi*8]
    lea r13,[r12+rbp]
    lea r14,[r13+rbp]
    lea r15,[r14+rbp]
    mov rcx,[rdi+8]
    mov rdi,[rdi]
.p2align 5
.Louter:
    lea rax,[r11+rdi*8]
    vbroadcastsd zmm20,[rax]
    vbroadcastsd zmm21,[rax+rbp]
    lea rax,[rax+rbp*2]
    vbroadcastsd zmm22,[rax]
    vbroadcastsd zmm23,[rax+rbp]
    vsubpd zmm20,zmm20,zmm30
    vsubpd zmm21,zmm21,zmm30
    vaddpd zmm22,zmm22,zmm30
    vaddpd zmm23,zmm23,zmm30
    xor edx,edx
.p2align 5
.Lboxes:
    mov rax,rbx
    sub rax,rdx
    cmp rax,8
    jae .Lall
    mov r15d,-1
    bzhi eax,r15d,eax
    kmovb k1,eax
    lea r15,[r14+rbp]
    jmp .Ltest
.Lall:
    kxnorb k1,k1,k1
.Ltest:
    vmovupd zmm0{k1}{z},[r12+rdx*8]
    vmovupd zmm1{k1}{z},[r13+rdx*8]
    vmovupd zmm2{k1}{z},[r14+rdx*8]
    vmovupd zmm3{k1}{z},[r15+rdx*8]
    vcmplepd k2{k1},zmm0,zmm22
    vcmplepd k2{k2},zmm1,zmm23
    vcmpgepd k2{k2},zmm2,zmm20
    vcmpgepd k2{k2},zmm3,zmm21
    kmovb eax,k2
    test eax,eax
    jnz .Lhits
.Lmore:
    add rdx,8
    cmp rdx,rbx
    jb .Lboxes
    inc rdi
    dec rcx
    jnz .Louter
    xor eax,eax
.Lout:
    vzeroupper
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
.Lhits:
    push rcx
    push rsi
.Lhit:
    tzcnt ecx,eax
    blsr eax,eax
    add rcx,rdx
    add rcx,[rsp]
    shl rcx,5
    vmovdqu ymm4,[r10+rcx]
    vmovupd zmm5,[r8+rcx*2]
    vmovupd zmm6,[r9+rcx*2]
    mov rcx,rdi
    shl rcx,5
    kxorb k3,k3,k3
    .irp i,0,1,2,3,4,5,6,7
    vpaddd ymm7,ymm4,[r10+rcx+4*\i]{1to8}
    vpsrld ymm8,ymm7,31
    vpaddd ymm7,ymm7,ymm8
    vpsrad ymm7,ymm7,1
    vcvtdq2ps ymm7,ymm7
    vmulps ymm7,ymm7,ymm31
    vcvttps2dq ymm7,ymm7
    vpcmpnltd k4,ymm7,ymm29
    vcvtdq2pd zmm7,ymm7
    vsubpd zmm9,zmm5,[r8+rcx*2+8*\i]{1to8}
    vsubpd zmm10,zmm6,[r9+rcx*2+8*\i]{1to8}
    vmulpd zmm9,zmm9,zmm9
    vfmadd231pd zmm9,zmm10,zmm10
    vmulpd zmm7,zmm7,zmm7
    vcmplepd k2{k4},zmm9,zmm7
    korb k3,k3,k2
    .endr
    kortestb k3,k3
    jnz .Lnear
    test eax,eax
    jnz .Lhit
    pop rsi
    pop rcx
    jmp .Lmore
.Lnear:
    pop rsi
    pop rcx
    mov eax,1
    jmp .Lout
.size pancake_lines_near,.-pancake_lines_near
.section .note.GNU-stack,"",@progbits
#endif
