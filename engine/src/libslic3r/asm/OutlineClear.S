#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.p2align 6
.Llanes:
    .long 0,1,2,3,4,5,6,7
.Lone:
    .double 1.0
.text
.globl pancake_outline_clear
.hidden pancake_outline_clear
.type pancake_outline_clear,@function
.p2align 5
pancake_outline_clear:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    mov r8,[rdi]
    mov r9,[rdi+8]
    mov r10,[rdi+16]
    mov r11,[rdi+24]
    mov r12,[rdi+32]
    mov r13,[rdi+40]
    mov rbp,[rdi+48]
    lea r14,[rbp*8]
    vbroadcastsd zmm30,xmm0
    vmulsd xmm1,xmm0,xmm0
    vbroadcastsd zmm31,xmm1
    vbroadcastsd zmm29,[rip+.Lone]
    vpxord zmm28,zmm28,zmm28
    vmovdqa32 ymm27,[rip+.Llanes]
    xor edi,edi
.p2align 5
.Lpoints:
    lea rax,[r13+rdi*8]
    vbroadcastsd zmm20,[rax]
    vbroadcastsd zmm21,[rax+r14]
    lea rax,[rax+r14*2]
    vbroadcastsd zmm22,[rax]
    vbroadcastsd zmm23,[rax+r14]
    vsubpd zmm20,zmm20,zmm30
    vsubpd zmm21,zmm21,zmm30
    vaddpd zmm22,zmm22,zmm30
    vaddpd zmm23,zmm23,zmm30
    xor esi,esi
.p2align 5
.Lboxes:
    mov rax,rbp
    sub rax,rsi
    mov ecx,8
    cmp rax,rcx
    cmova rax,rcx
    mov ecx,-1
    bzhi ecx,ecx,eax
    kmovb k1,ecx
    lea rbx,[r13+rsi*8]
    vmovupd zmm0{k1}{z},[rbx]
    vmovupd zmm1{k1}{z},[rbx+r14]
    lea rbx,[rbx+r14*2]
    vmovupd zmm2{k1}{z},[rbx]
    vmovupd zmm3{k1}{z},[rbx+r14]
    vcmplepd k2{k1},zmm0,zmm22
    vcmplepd k2{k2},zmm1,zmm23
    vcmpgepd k2{k2},zmm2,zmm20
    vcmpgepd k2{k2},zmm3,zmm21
    kmovb edx,k2
    test edx,edx
    jz .Lnext_boxes
.Lhit:
    tzcnt ebx,edx
    blsr edx,edx
    add rbx,rsi
    lea ecx,[rbx*8]
    vpbroadcastd ymm25,ecx
    vpaddd ymm25,ymm25,ymm27
    shl rbx,5
    vmovdqu32 ymm24,[r12+rbx]
    vmovupd zmm4,[r8+rbx*2]
    vmovupd zmm5,[r9+rbx*2]
    vmovupd zmm6,[r10+rbx*2]
    vmovupd zmm7,[r11+rbx*2]
    vsubpd zmm6,zmm6,zmm4
    vsubpd zmm7,zmm7,zmm5
    vmulpd zmm8,zmm6,zmm6
    vfmadd231pd zmm8,zmm7,zmm7
    vdivpd zmm8,zmm29,zmm8
    mov rcx,rdi
    shl rcx,6
    lea eax,[rdi*8]
    kxorb k7,k7,k7
    .irp i,0,1,2,3,4,5,6,7
    vbroadcastsd zmm9,[r8+rcx+8*\i]
    vbroadcastsd zmm10,[r9+rcx+8*\i]
    vsubpd zmm9,zmm9,zmm4
    vsubpd zmm10,zmm10,zmm5
    vmulpd zmm11,zmm9,zmm6
    vfmadd231pd zmm11,zmm10,zmm7
    vmulpd zmm11,zmm11,zmm8
    vmaxpd zmm11,zmm11,zmm28
    vminpd zmm11,zmm11,zmm29
    vfnmadd231pd zmm9,zmm11,zmm6
    vfnmadd231pd zmm10,zmm11,zmm7
    vmulpd zmm9,zmm9,zmm9
    vfmadd231pd zmm9,zmm10,zmm10
    lea ebx,[rax+\i]
    vpbroadcastd ymm12,ebx
    vpcmpneqd k3,ymm12,ymm24
    vpcmpneqd k3{k3},ymm12,ymm25
    vcmplepd k3{k3},zmm9,zmm31
    korb k7,k7,k3
    .endr
    kortestb k7,k7
    jnz .Lclose
    test edx,edx
    jnz .Lhit
.Lnext_boxes:
    add rsi,8
    cmp rsi,rbp
    jb .Lboxes
    inc rdi
    cmp rdi,rbp
    jb .Lpoints
    mov eax,1
    jmp .Lout
.Lclose:
    xor eax,eax
.Lout:
    vzeroupper
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
.size pancake_outline_clear,.-pancake_outline_clear
.section .note.GNU-stack,"",@progbits
#endif
