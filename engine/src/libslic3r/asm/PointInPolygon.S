#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.balign 64
.X:
.quad 0,2,4,6,8,10,12,14
.Y:
.quad 1,3,5,7,9,11,13,15
.text
.macro edges next
    vpbroadcastq zmm6,[r10]
    vpermt2q zmm10,zmm24,zmm11
    valignq zmm6,zmm10,zmm6,7
    vpcmpgtq k6,zmm0,zmm6
    vpcmpgtq k7,zmm10,zmm0
    vpcmpeqq k0{k2},zmm0,zmm10
    korw k5,k5,k0
    vpcmpeqq k0{k2},zmm1,zmm4
    kxnorw k2,k6,k7
    kandw k0,k0,k2
    korw k5,k5,k0
    kandnw k0,k6,k7
    kandw k0,k0,k3
    kxorw k4,k4,k0
    kandw k3,k3,k2
    kortestw k3,k3
    jz \next
    vpsubq zmm6,zmm6,zmm0
    vpsubq zmm7,zmm10,zmm0
    vpsubq zmm8,zmm3,zmm1
    vpsubq zmm9,zmm4,zmm1
    vpmullq zmm6,zmm6,zmm8
    vpmullq zmm7,zmm7,zmm9
    vpsubq zmm6,zmm6,zmm7
    vpcmpeqq k2{k3},zmm6,zmm26
    vpcmpgtq k6,zmm6,zmm26
    korw k5,k5,k2
    kxorw k6,k6,k1
    kandw k6,k6,k3
    kxorw k4,k4,k6
    jmp \next
.endm
.globl pancake_contains
.hidden pancake_contains
.type pancake_contains,@function
.p2align 5
pancake_contains:
    shl rsi,4
    add rsi,rdi
    vmovdqa64 zmm24,[rip+.X]
    vmovdqa64 zmm25,[rip+.Y]
    vpxord zmm26,zmm26,zmm26
    lea r11,[rsi-128]
    mov r9,rdi
    lea r10,[rsi-16]
    vpbroadcastq zmm0,[rdx]
    vpbroadcastq zmm1,[rdx+8]
    vpbroadcastq zmm2,[rsi-8]
    kxorw k4,k4,k4
    kxorw k5,k5,k5
    cmp r9,r11
    ja .stail
.p2align 5
.sloop:
    vmovdqu64 zmm10,[r9]
    vmovdqu64 zmm11,[r9+64]
.smask:
    vmovdqa64 zmm3,zmm25
    vpermi2q zmm3,zmm10,zmm11
    valignq zmm4,zmm3,zmm2,7
    vpcmpgtq k1,zmm1,zmm3
    vpcmpeqq k2,zmm1,zmm3
    vpcmpgtq k0,zmm1,zmm4
    kxorw k3,k1,k0
    kortestw k3,k2
    jnz .sexact
.snext:
    vmovdqa64 zmm2,zmm3
    lea r10,[r9+112]
    add r9,128
    cmp r9,r11
    jbe .sloop
    cmp r9,rsi
    jb .stail
    kmovw eax,k4
    popcnt eax,eax
    and eax,1
    mov edx,-1
    kortestw k5,k5
    cmovnz eax,edx
    vzeroupper
    ret
.p2align 4
.sexact:
    edges .snext
.stail:
    mov rax,rsi
    sub rax,r9
    shr eax,3
    mov edi,0xffff
    bzhi eax,edi,eax
    kmovw k6,eax
    shr eax,8
    kmovw k7,eax
    vbroadcasti32x4 zmm10,[rsi-16]
    vmovdqa64 zmm11,zmm10
    vmovdqu64 zmm10{k6},[r9]
    vmovdqu64 zmm11{k7},[r9+64]
    jmp .smask
.size pancake_contains,.-pancake_contains
.section .note.GNU-stack,"",@progbits
#endif
