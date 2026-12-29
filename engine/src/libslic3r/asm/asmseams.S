#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.section .rodata
.p2align 3
.Lone:
    .double 1.0
.Lsign:
    .quad 0x8000000000000000
.Linfinity:
    .quad 0x7ff0000000000000
.Lambiguous:
    .quad 0x7ff8000000000000
.Lopposing:
    .double -0.85

.text
.macro function name
.globl \name
.hidden \name
.type \name,@function
.p2align 5
\name:
.endm

.macro reduce_min
    vextractf64x4 ymm19,zmm18,1
    vminpd ymm18,ymm18,ymm19
    vextractf64x2 xmm19,ymm18,1
    vminpd xmm18,xmm18,xmm19
    vunpckhpd xmm19,xmm18,xmm18
    vminsd xmm18,xmm18,xmm19
.endm

.macro project
    vmovapd zmm6,[rax+64]
    vmovapd zmm7,[rax+192]
    vmovapd zmm8,[rax]
    vmovapd zmm9,[rax+128]
    vsubpd zmm10,zmm9,zmm8
    vsubpd zmm11,zmm7,zmm6
    vsubpd zmm12,zmm0,zmm8
    vsubpd zmm13,zmm1,zmm6
    vmulpd zmm14,zmm10,zmm10
    vmulpd zmm15,zmm11,zmm11
    vaddpd zmm14,zmm14,zmm15
    vmulpd zmm16,zmm10,zmm12
    vmulpd zmm17,zmm11,zmm13
    vaddpd zmm16,zmm16,zmm17
    vcmpneqpd k2,zmm14,zmm5
    vdivpd zmm16{k2}{z},zmm16,zmm14
.endm

.macro squared
    vmaxpd zmm16,zmm16,zmm5
    vcmpgepd k2,zmm16,[rip+.Lone]{1to8}
    vmulpd zmm15,zmm10,zmm16
    vmulpd zmm17,zmm11,zmm16
    vsubpd zmm15,zmm12,zmm15
    vsubpd zmm17,zmm13,zmm17
    vsubpd zmm15{k2},zmm0,zmm9
    vsubpd zmm17{k2},zmm1,zmm7
    vmulpd zmm15,zmm15,zmm15
    vmulpd zmm17,zmm17,zmm17
    vaddpd zmm18,zmm15,zmm17
.endm

function pancake_seam_distance
    vbroadcastsd zmm0,xmm0
    vbroadcastsd zmm1,xmm1
    vbroadcastsd zmm2,[rip+.Lone]
    vsubpd zmm3,zmm0,zmm2
    vaddpd zmm4,zmm0,zmm2
    vxorpd xmm5,xmm5,xmm5
    kxorw k6,k6,k6
    kxorw k7,k7,k7
.p2align 5
.Lslab:
    vcmpltpd k1,zmm1,[rsi+128]
    vcmpltpd k2,zmm1,[rsi+192]
    vcmpltpd k3,zmm4,[rsi]
    vcmplepd k4,zmm3,[rsi+64]
    kxorw k1,k1,k2
    kandnw k5,k3,k4
    kandw k2,k1,k3
    kxorw k6,k6,k1
    kxorw k7,k7,k2
    kmovw ecx,k5
    test ecx,ecx
    jz .Lnext_slab
.Lchain:
    bsf eax,ecx
    mov eax,[rsi+rax*4+256]
    shl rax,8
    add rax,rdi
    project
    vcmpltpd k1,zmm1,zmm6
    vcmpltpd k2,zmm1,zmm7
    kxorw k1,k1,k2
    kortestw k1,k1
    jz .Lproject
    vminpd zmm18,zmm8,zmm9
    vmaxpd zmm19,zmm8,zmm9
    vcmpltpd k3{k1},zmm0,zmm18
    vcmplepd k4{k1},zmm0,zmm19
    kandnw k4,k3,k4
    kortestw k4,k4
    jz .Lcrossings
    vdivpd zmm20{k4}{z},zmm13,zmm11
    vmulpd zmm20,zmm20,zmm10
    vaddpd zmm20,zmm20,zmm8
    vcmpeqpd k2{k4},zmm0,zmm20
    kortestw k2,k2
    jnz .Lboundary
    vcmpltpd k2{k4},zmm0,zmm20
    korw k3,k3,k2
.Lcrossings:
    kxorw k7,k7,k3
.Lproject:
    squared
    vminpd zmm2,zmm2,zmm18
    lea eax,[rcx-1]
    and ecx,eax
    jnz .Lchain
.Lnext_slab:
    add rsi,320
    cmp rsi,rdx
    jb .Lslab
    kmovw eax,k6
    test al,al
    jnp .Lmiss
    vmovapd zmm18,zmm2
    reduce_min
    vsqrtsd xmm0,xmm18,xmm18
    kmovw eax,k7
    test al,al
    jp .Lreturn
    vmovq xmm3,[rip+.Lsign]
    vxorpd xmm0,xmm0,xmm3
.Lreturn:
    vzeroupper
    ret
.Lmiss:
    vmovsd xmm0,[rip+.Lambiguous]
    jmp .Lreturn
.Lboundary:
    vxorpd xmm0,xmm0,xmm0
    jmp .Lreturn
.size pancake_seam_distance,.-pancake_seam_distance

.macro traverse nearest
    vbroadcastsd zmm0,xmm0
    vbroadcastsd zmm1,xmm1
    vxorpd xmm5,xmm5,xmm5
    xor r8d,r8d
    xor eax,eax
.p2align 4
.Lvisit\@:
    test eax,eax
    js .Lleaf\@
    lea rax,[rax+rax*4]
    shl rax,6
    add rax,rsi
    vmovapd zmm6,[rax]
    vmovapd zmm7,[rax+128]
    vsubpd zmm8,zmm0,[rax+64]
    vsubpd zmm9,zmm1,[rax+192]
    vsubpd zmm6,zmm6,zmm0
    vsubpd zmm7,zmm7,zmm1
    vmaxpd zmm6,zmm6,zmm8
    vmaxpd zmm7,zmm7,zmm9
    vmaxpd zmm6,zmm6,zmm5
    vmaxpd zmm7,zmm7,zmm5
    vmulpd zmm17,zmm6,zmm6,{rd-sae}
    vfmadd231pd zmm17,zmm7,zmm7,{rd-sae}
    vcmpltpd k1,zmm17,zmm2
    kmovw edx,k1
    test edx,edx
    jz .Lpop\@
    bsf ecx,edx
    lea r9d,[rdx-1]
    test edx,r9d
    jz .Lsingle\@
.if \nearest
    vmovapd zmm18,zmm17
    reduce_min
    vbroadcastsd zmm18,xmm18
    vcmpeqpd k2,zmm18,zmm17
    kmovw ecx,k2
    bsf ecx,ecx
.endif
    btr edx,ecx
    kmovw k1,edx
    vmovdqu32 ymm6,[rax+256]
    vpcompressd [rsp+r8*4]{k1},ymm6
.if \nearest
    vcompresspd [rsp+r8*8+384]{k1},zmm17
.endif
    popcnt edx,edx
    add r8d,edx
.Lsingle\@:
    mov eax,[rax+rcx*4+256]
    jmp .Lvisit\@
.Lleaf\@:
    not eax
    shl rax,8
    add rax,rdi
    project
    squared
.if \nearest
    reduce_min
    vminsd xmm2,xmm2,xmm18
    vbroadcastsd zmm2,xmm2
.else
    vcmpltpd k1,zmm18,zmm2
    vcmpneqpd k2{k1},zmm14,zmm5
    kortestw k2,k2
    jz .Lpop\@
    vsqrtpd zmm14,zmm14
    vdivpd zmm10{k2}{z},zmm10,zmm14
    vdivpd zmm11{k2}{z},zmm11,zmm14
    vmulpd zmm12,zmm12,zmm11
    vmulpd zmm13,zmm13,zmm10
    vsubpd zmm12,zmm12,zmm13
    vcmplepd k3{k2},zmm12,zmm5
    vcmpgtpd k4{k2},zmm12,zmm4
    vsqrtpd zmm18,zmm18
    vcmplepd k3{k3},zmm18,zmm3
    kandnw k4,k3,k4
    kmovw ecx,k3
    kmovw edx,k4
    popcnt ecx,ecx
    popcnt edx,edx
    lea eax,[r10+rcx]
    cmp eax,16
    ja .Lspill
    lea eax,[r11+rdx]
    cmp eax,16
    ja .Lspill
    vcompresspd [rsp+r10*8+384]{k3},zmm10
    vcompresspd [rsp+r10*8+512]{k3},zmm11
    vcompresspd [rsp+r11*8+640]{k4},zmm10
    vcompresspd [rsp+r11*8+768]{k4},zmm11
    add r10d,ecx
    add r11d,edx
.endif
.Lpop\@:
    test r8d,r8d
    jz .Ldone\@
    dec r8d
.if \nearest
    vucomisd xmm2,[rsp+r8*8+384]
    jbe .Lpop\@
.endif
    mov eax,[rsp+r8*4]
    jmp .Lvisit\@
.Ldone\@:
.endm

function pancake_seam_nearest
    sub rsp,1152
    vbroadcastsd zmm2,[rip+.Linfinity]
    traverse 1
    vsqrtsd xmm0,xmm2,xmm2
    add rsp,1152
    vzeroupper
    ret
.size pancake_seam_nearest,.-pancake_seam_nearest

function pancake_seam_within
    sub rsp,896
    vbroadcastsd zmm2,xmm2
    vbroadcastsd zmm3,xmm3
    vbroadcastsd zmm4,xmm4
    xor r10d,r10d
    xor r11d,r11d
    traverse 0
    xor eax,eax
    test r11d,r11d
    jz .Lgap_done
    test r10d,r10d
    jz .Lgap_done
    mov ecx,-1
    bzhi ecx,ecx,r10d
    kmovw k1,ecx
    shr ecx,8
    kmovw k2,ecx
    vmovupd zmm6{k1}{z},[rsp+384]
    vmovupd zmm7{k1}{z},[rsp+512]
    vmovupd zmm8{k2}{z},[rsp+448]
    vmovupd zmm9{k2}{z},[rsp+576]
    vbroadcastsd zmm4,[rip+.Lopposing]
.Lcompare:
    dec r11d
    vbroadcastsd zmm10,[rsp+r11*8+640]
    vbroadcastsd zmm11,[rsp+r11*8+768]
    vmulpd zmm12,zmm6,zmm10
    vmulpd zmm13,zmm7,zmm11
    vmulpd zmm14,zmm8,zmm10
    vmulpd zmm15,zmm9,zmm11
    vaddpd zmm12,zmm12,zmm13
    vaddpd zmm14,zmm14,zmm15
    vminpd zmm12,zmm12,zmm14
    vcmpltpd k1,zmm12,zmm4
    kortestw k1,k1
    jnz .Lfound
    test r11d,r11d
    jnz .Lcompare
.Lgap_done:
    add rsp,896
    vzeroupper
    ret
.Lfound:
    mov eax,1
    jmp .Lgap_done
.Lspill:
    mov eax,-1
    jmp .Lgap_done
.size pancake_seam_within,.-pancake_seam_within

.section .rodata
.p2align 2
.Labs:
    .long 0x7fffffff
.Lone_f:
    .float 1.0
.Ltiny:
    .float 1e-20
.Lray_slack:
    .float 1.000001
.Lrelative:
    .float 0.0001
.Lleast:
    .float 0.00001
.Lbary:
    .float 0.99999

.text
.macro ray_axis axis, dir, scalar, inv
    vbroadcastss \dir,[r8+\axis*4]
    vpandd ymm10,\dir,[rip+.Labs]{1to8}
    vucomiss xmm10,[rip+.Ltiny]
    jb .Lscalar_ray
    vdivss xmm10,xmm11,\scalar
    vbroadcastss \inv,xmm10
.endm

.macro slabs axis, origin, inv
    vmovups ymm10,[rax+\axis*32]
    vmovups ymm11,[rax+\axis*32+96]
    vsubps ymm10,ymm10,\origin
    vsubps ymm11,ymm11,\origin
    vmulps ymm10,ymm10,\inv
    vmulps ymm11,ymm11,\inv
.if \axis == 0
    vminps ymm12,ymm10,ymm11
    vmaxps ymm13,ymm10,ymm11
.else
    vminps ymm14,ymm10,ymm11
    vmaxps ymm15,ymm10,ymm11
    vmaxps ymm12,ymm12,ymm14
    vminps ymm13,ymm13,ymm15
.endif
.endm

.macro cross result, a, b, c, d
    vmulps \result,\a,\b
    vmulps ymm29,\c,\d
    vsubps \result,\result,ymm29
.endm

.macro dot result, x, y, z, a, b, c
    vmulps \result,\x,\a
    vmulps ymm29,\y,\b
    vmulps ymm30,\z,\c
    vaddps \result,\result,ymm29
    vaddps \result,\result,ymm30
.endm

function pancake_seam_rays
    mov rax,[rsp+8]
    push r12
    push r13
    sub rsp,2048
    vbroadcastss ymm0,[rax]
    vbroadcastss ymm1,[rax+4]
    vbroadcastss ymm2,[rax+8]
    vxorps xmm9,xmm9,xmm9
.Lray:
    vmovss xmm11,[rip+.Lone_f]
    ray_axis 0,ymm3,xmm3,ymm6
    ray_axis 1,ymm4,xmm4,ymm7
    ray_axis 2,ymm5,xmm5,ymm8
    mov r10,rdx
    xor r11d,r11d
    mov dword ptr [r8+12],0
.Lgroup:
    cmp r10,rcx
    je .Lend_ray
    mov rax,r10
    add r10,228
.p2align 5
.Lray_node:
    slabs 0,ymm0,ymm6
    slabs 1,ymm1,ymm7
    slabs 2,ymm2,ymm8
    vcmpltps k1,ymm9,ymm13
    vmulps ymm13,ymm13,[rip+.Lray_slack]{1to8}
    vcmpleps k2{k1},ymm12,ymm13
    kmovw r12d,k2
    mov r13d,[rax+224]
    bzhi r12d,r12d,r13d
    test r12d,r12d
    jz .Lray_pop
    bsr r13d,r12d
    btr r12d,r13d
    test r12d,r12d
    jz .Lray_direct
    kmovw k2,r12d
    cmp r11d,504
    ja .Lscalar_ray
    vmovdqu32 ymm10,[rax+192]
    vpcompressd [rsp+r11*4]{k2},ymm10
    popcnt r12d,r12d
    add r11d,r12d
.Lray_direct:
    mov eax,[rax+r13*4+192]
    jmp .Lray_child
.Lray_pop:
    test r11d,r11d
    jz .Lgroup
    dec r11d
    mov eax,[rsp+r11*4]
.Lray_child:
    test eax,eax
    js .Ltriangle
    imul rax,rax,228
    add rax,rdi
    jmp .Lray_node
.Ltriangle:
    not eax
    imul rax,rax,420
    add rax,rsi
    vmovups ymm10,[rax+96]
    vmovups ymm11,[rax+128]
    vmovups ymm12,[rax+160]
    vmovups ymm13,[rax+192]
    vmovups ymm14,[rax+224]
    vmovups ymm15,[rax+256]
    vsubps ymm16,ymm0,[rax]
    vsubps ymm17,ymm1,[rax+32]
    vsubps ymm18,ymm2,[rax+64]
    cross ymm19,ymm4,ymm15,ymm5,ymm14
    cross ymm20,ymm5,ymm13,ymm3,ymm15
    cross ymm21,ymm3,ymm14,ymm4,ymm13
    cross ymm22,ymm17,ymm12,ymm18,ymm11
    cross ymm23,ymm18,ymm10,ymm16,ymm12
    cross ymm24,ymm16,ymm11,ymm17,ymm10
    dot ymm25,ymm10,ymm11,ymm12,ymm19,ymm20,ymm21
    dot ymm26,ymm16,ymm17,ymm18,ymm19,ymm20,ymm21
    dot ymm27,ymm3,ymm4,ymm5,ymm22,ymm23,ymm24
    dot ymm28,ymm13,ymm14,ymm15,ymm22,ymm23,ymm24
    vpbroadcastd ymm10,dword ptr [rip+.Labs]
    vpandd ymm16,ymm16,ymm10
    vpandd ymm17,ymm17,ymm10
    vpandd ymm18,ymm18,ymm10
    vaddps ymm16,ymm16,ymm17
    vaddps ymm16,ymm16,ymm18
    vmovups ymm11,[rax+288]
    vmovups ymm12,[rax+320]
    vbroadcastss ymm13,[rip+.Lrelative]
    vbroadcastss ymm14,[rip+.Lleast]
    vmulps ymm15,ymm16,ymm11
    vaddps ymm15,ymm15,ymm12
    vmulps ymm15,ymm15,ymm13
    vaddps ymm15,ymm15,ymm14
    vaddps ymm16,ymm16,ymm11
    vmulps ymm16,ymm16,ymm13
    vmulps ymm16,ymm16,ymm12
    vaddps ymm16,ymm16,ymm14
    vsubps ymm17,ymm25,ymm26
    vsubps ymm17,ymm17,ymm27
    vmulps ymm18,ymm28,ymm25
    vpandd ymm25,ymm25,ymm10
    vpandd ymm26,ymm26,ymm10
    vpandd ymm27,ymm27,ymm10
    vpandd ymm17,ymm17,ymm10
    vpandd ymm28,ymm28,ymm10
    vaddps ymm25,ymm25,ymm15
    vaddps ymm26,ymm26,ymm27
    vaddps ymm26,ymm26,ymm17
    vmulps ymm26,ymm26,[rip+.Lbary]{1to8}
    vsubps ymm26,ymm26,ymm15
    vsubps ymm26,ymm26,ymm15
    vcmpltps k1,ymm16,ymm28
    vcmpltps k2{k1},ymm18,ymm9
    vcmpltps k3,ymm25,ymm26
    korw k3,k2,k3
    knotw k3,k3
    kmovw r12d,k3
    mov r13d,[rax+416]
    bzhi r12d,r12d,r13d
    test r12d,r12d
    jz .Lray_pop
    kmovw k1,r12d
    popcnt r12d,r12d
    add r12d,[r8+12]
    cmp r12d,8
    ja .Lscalar_ray
    vmovdqu32 ymm10,[rax+352]
    vmovdqu32 ymm11,[rax+384]
    mov eax,[r8+12]
    vpcompressd [r8+rax*4+16]{k1},ymm10
    vpcompressd [r8+rax*4+48]{k1},ymm11
    mov [r8+12],r12d
    jmp .Lray_pop
.Lscalar_ray:
    mov dword ptr [r8+12],-1
.Lend_ray:
    add r8,80
    cmp r8,r9
    jb .Lray
    add rsp,2048
    pop r13
    pop r12
    vzeroupper
    ret
.size pancake_seam_rays,.-pancake_seam_rays

.section .rodata
.p2align 2
.Lepsilon:
    .float 0.0001
.Lmax_float:
    .long 0x7f7fffff

.text
.macro kd nearest
    push rbx
    push rbp
    push r12
    push r13
    sub rsp,1024
    vmovq xmm6,[r8]
    vinsertps xmm6,xmm6,[r8+8],32
    vbroadcastss xmm7,[rip+.Lepsilon]
    mov r8d,7
    kmovw k1,r8d
    xor r10d,r10d
    xor r11d,r11d
    xor ebp,ebp
.if \nearest
    mov rax,-1
    vbroadcastss xmm0,[rip+.Lmax_float]
.else
    xor eax,eax
    vbroadcastss xmm0,xmm0
.endif
.p2align 4
.Lkd_node\@:
    cmp r10,rsi
    jae .Lkd_pop\@
    mov r8,[rdi+r10*8]
    cmp r8,-1
    je .Lkd_pop\@
    mov rbx,r8
    imul rbx,rcx
    vmovups xmm1{k1}{z},[rdx+rbx]
    vsubps xmm1,xmm6,xmm1
    vmulps xmm2,xmm1,xmm1
    vmovmskps r12d,xmm1
    vmovshdup xmm3,xmm2
    vaddss xmm3,xmm2,xmm3
    vpermilps xmm4,xmm2,0xaa
    vaddss xmm3,xmm3,xmm4
.if \nearest
    vucomiss xmm0,xmm3
    cmovae rax,r8
    vbroadcastss xmm3,xmm3
    vminps xmm0,xmm0,xmm3
.else
    vucomiss xmm0,xmm3
    jbe .Lkd_descend\@
    cmp eax,64
    jae .Lkd_full\@
    mov [r9+rax*8],r8
    inc eax
.endif
.Lkd_descend\@:
    lea r10,[r10+r10+1]
    cmp r10,rsi
    jae .Lkd_pop\@
    vaddps xmm5,xmm0,xmm7
    vcmpltps k2,xmm2,xmm5
    kmovw r13d,k2
    mov ebx,ebp
    inc ebp
    xor r8d,r8d
    cmp ebp,3
    cmove ebp,r8d
    bt r13d,ebx
    jnc .Lkd_one\@
    lea r8,[r10+1]
    mov [rsp+r11*8],r8
    mov [rsp+r11*8+512],ebp
    inc r11d
    jmp .Lkd_node\@
.Lkd_one\@:
    bt r12d,ebx
    cmc
    adc r10,0
    jmp .Lkd_node\@
.Lkd_pop\@:
    test r11d,r11d
    jz .Lkd_finish\@
    dec r11d
    mov r10,[rsp+r11*8]
    mov ebp,[rsp+r11*8+512]
    jmp .Lkd_node\@
.if !\nearest
.Lkd_full\@:
    mov eax,-1
.endif
.Lkd_finish\@:
    add rsp,1024
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
.endm

function pancake_seam_closest
    kd 1
.size pancake_seam_closest,.-pancake_seam_closest

function pancake_seam_nearby
    kd 0
.size pancake_seam_nearby,.-pancake_seam_nearby

function pancake_seam_weights
    vbroadcastss zmm0,xmm0
    vbroadcastss zmm1,[rdi]
    vbroadcastss zmm2,[rdi+4]
    vbroadcastss zmm3,[rdi+8]
    vmulps zmm4,zmm0,zmm0
    vsubps zmm1,zmm1,[rsi]
    vsubps zmm2,zmm2,[rsi+64]
    vsubps zmm3,zmm3,[rsi+128]
    vmulps zmm5,zmm1,zmm1
    vmulps zmm6,zmm2,zmm2
    vmulps zmm7,zmm3,zmm3
    vaddps zmm8,zmm5,zmm6
    vaddps zmm8,zmm8,zmm7
    vcmpltps k1,zmm8,zmm4
    kmovw eax,k1
    test eax,eax
    jz .Lweighted
    vaddps zmm6,zmm6,zmm7
    vaddps zmm5,zmm5,zmm6
    vsqrtps zmm5,zmm5
    vmulps zmm1{k1}{z},zmm1,[rsi+192]
    vmulps zmm2,zmm2,[rsi+256]
    vmulps zmm3,zmm3,[rsi+320]
    vaddps zmm2,zmm2,zmm3
    vaddps zmm1,zmm1,zmm2
    vpandd zmm1,zmm1,[rip+.Labs]{1to16}
    vsubps zmm1,zmm0,zmm1
    vsubps zmm5,zmm0,zmm5
    vaddps zmm1,zmm1,zmm5
    vmovups [rdx],zmm1
.Lweighted:
    vzeroupper
    ret
.size pancake_seam_weights,.-pancake_seam_weights

.section .note.GNU-stack,"",@progbits
#endif
