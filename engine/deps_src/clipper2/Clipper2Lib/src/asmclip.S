#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix

.set MAXK, 524288
.set MAXM, 2097152
.set MAXR, 2097152
.set MAXN, 16777216

.set HERE, 131072
.macro region name, bytes, skew=0
.set HERE, HERE + \skew
.set \name, HERE
.set HERE, (HERE + \bytes + 8191) / 4096 * 4096
.endm

region CXC,   8*MAXK+512, 64
region BXC,   8*MAXK+512, 384
region BYC,   8*MAXK+512, 704
region TYC,   8*MAXK+512, 1024
region DXC,   8*MAXK+512, 1344
region N1C,   8*MAXK+512, 1664
region N2C,   8*MAXK+512, 2304
region OREC,  4*MAXK+512, 3840
region COLD,  32*MAXK+512, 1984
region WHERE, 4*MAXK+512, 2624
region ORD,   4*MAXK+512, 2944
region TMPO,  4*MAXK+512, 3264
region STACK, 4*MAXK+512, 3584
region MINS,  32*MAXM+512
region MINT,  32*MAXM+512, 1024
region NODES, 32*MAXM+512
region SEGS,  32*MAXK+512
region SEGT,  32*MAXK+512, 1024
region JOINS, 8*MAXM+512
region RECS,  16*MAXR+512, 2048
region OUTC,  4*MAXR+512
region PTS,   16*MAXN+512, 1024
region OPS,   32*MAXN+512, 3072
region FLATX, 8*MAXN+512, 256
region FLATY, 8*MAXN+512, 1600
region RECX,  64*MAXR+512, 2816
region SPLITS, 8*MAXM+512
region TREE,  8*MAXR+512
region OUTP,  16*MAXN+512, 512
region LOADS, 16*MAXR+512
region IDS,   4*MAXN+512, 320
region CUTS,  4*MAXN+512, 832
region LINES, MAXN/8+512, 1408
.set CTX_BYTES, HERE
.set RX, RECX-4*RECS
.set XLEFT, 0
.set XRIGHT, 16
.set XPATH, 32
.set XCNT, 36
.set XHEAD, 40
.set XTAIL, 44
.set XSEEN, 48
.set XNODE, 52
.set XINDEX, 56

.set H_XY, 0
.set H_COUNTS, 8
.set H_NPOINTS, 16
.set H_NPATHS, 24
.set H_STATUS, 28
.set H_TREEPTR, 32
.set H_NTREE, 40
.set H_LOADS, 48
.set H_NLOADS, 56
.set H_OPEN, 60
.set H_OP, 64
.set H_FILL, 68
.set H_REV, 72
.set H_PRES, 76
.set H_SIGN, 80
.set H_SYM, 84
.set H_TYPE, 88
.set H_NMIN, 92
.set H_MINCUR, 96
.set H_RECEND, 100
.set H_NODEEND, 104
.set H_SEGEND, 108
.set H_JOINEND, 112
.set H_STACKN, 116
.set H_PTSEND, 468
.set H_CLEAN, 472
.set H_BOTY, 128
.set H_RSP, 136
.set H_REQ, 144
.set H_OUTPEND, 152
.set H_OUTCEND, 160
.set H_VM, 168
.set H_LTR, 172
.set H_HL, 176
.set H_HR, 184
.set H_PAIR, 192
.set H_T0, 200
.set H_T1, 208
.set H_T2, 216
.set H_T3, 224
.set H_NEWL, 256
.set H_NEWR, 288
.set H_DXL, 320
.set H_DXR, 328
.set H_TYL, 336
.set H_MOVED, 352
.set H_GROUP, 360
.set H_SHIFT, 368
.set H_GROUPS, 376
.set H_LO, 384
.set H_HI, 392
.set H_FROM, 400
.set H_HW, 408
.set H_COOL, 412
.set H_WAIT, 416
.set H_RUN, 420
.set H_TREE, 424
.set H_SPLITEND, 428
.set H_LAST, 432
.set H_BOX, 440
.set H_OPSEND, 456
.set H_CUT, 460
.set H_CUTS, 464
.set H_SPOT, 1024

.set OX, 0
.set OY, 8
.set ONEXT, 16
.set OPREV, 20
.set OREC_, 24
.set OHORZ, 28

.set RPTS, 0
.set ROWN, 4
.set RACT, 8

.set MY, 0
.set MX, 8
.set MVF, 16
.set MVB, 20
.set MMF, 24
.set MMB, 28

.set VTOP, 0
.set VMAX, 4
.set EID, 8
.set DIR, 12
.set WDX, 16
.set WC, 20
.set WC2, 24
.set META, 28

.set NA, 16
.set NB, 20

.set SKEY, 8
.set SL, 16
.set SR, 20
.set SLTR, 24

.set M_LEFT, 2
.set M_JL, 4
.set M_JR, 8
.set M_JOIN, 12

.set REQ_SUBJ, 0
.set REQ_NSUBJ, 8
.set REQ_DELTA, 16
.set REQ_MITER, 24
.set REQ_OP, 32
.set REQ_FILL, 36
.set REQ_REV, 40
.set REQ_PRES, 44
.set REQ_TREE, 48
.set REQ_OPEN, 52

.section .rodata
.p2align 6
c_starts:   .long MINS, RECS+16, NODES, SEGS, JOINS, 0, 0, 0
.p2align 6
c_tenth:    .double 0.25
c_third:    .double 0.35
c_hundred:  .double 100.0
c_one:      .double 1.0
c_two:      .double 2.0
c_half:     .double 0.5
c_dblmax:   .quad 0x7fefffffffffffff
c_gap:      .double 1.5
c_gapint:   .double 2.5
c_rate:     .double 1.0e-30
c_far:      .double -1.0e300
c_edge:     .double 9.0e18
c_close:    .double 8.881784197001252e-16
c_belowhalf: .quad 0x3fdfffffffffffff
c_flat:     .double 0.999
c_spike:    .double -0.999
c_tiny:     .double 0.001
c_four:     .double 4.0
c_signbit:  .quad 0x8000000000000000
c_absmask:  .quad 0x7fffffffffffffff, 0x7fffffffffffffff
.p2align 6
c_oddlanes: .quad 1, 3, 5, 7, 9, 11, 13, 15
.p2align 6
c_count: .quad 0, 1, 2, 3, 4, 5, 6, 7
c_count4: .long 0, 1, 2, 3, 4, 5, 6, 7
.p2align 6
c_swaps:
    .quad 1, 0, 2, 3, 4, 5, 6, 7
    .quad 0, 2, 1, 3, 4, 5, 6, 7
    .quad 0, 1, 3, 2, 4, 5, 6, 7
    .quad 0, 1, 2, 4, 3, 5, 6, 7
    .quad 0, 1, 2, 3, 5, 4, 6, 7
    .quad 0, 1, 2, 3, 4, 6, 5, 7
    .quad 0, 1, 2, 3, 4, 5, 7, 6
c_lanes: .byte 0, 2, 4, 6, 1, 3, 5, 7
c_tails: .byte 0, 1, 5, 21, 85, 87, 95, 127
c_order: .byte 0, 4, 1, 5, 2, 6, 3, 7
.p2align 4
c_signbit16: .quad 0x8000000000000000, 0

.text

.macro fn name
.p2align 5
.type \name, @function
\name:
.endm

.macro endfn name
.size \name, .-\name
.endm

.macro cross128 ax, ay, bx, by, cx, cy
    mov rax, \by
    sub rax, \ay
    mov r10, \cx
    sub r10, \bx
    imul r10
    mov r11, rax
    mov rcx, rdx
    mov rax, \bx
    sub rax, \ax
    mov r10, \cy
    sub r10, \by
    imul r10
    sub rax, r11
    sbb rdx, rcx
.endm

.macro joins_after_cross
    mov eax, [r15+rdi*4+OREC]
    test eax, eax
    jz 775f
    cmp dword ptr [r15+rdi*4+OREC-4], 0
    je 775f
    test rdi, rdi
    jz 775f
    dec rdi
    mov edx, 1
    call try_join_left
    inc rdi
775:
    cmp dword ptr [r15+rdi*4+OREC+4], 0
    je 776f
    lea rax, [rdi+2]
    cmp rax, r14
    jae 776f
    cmp dword ptr [r15+rdi*4+OREC+8], 0
    je 776f
    inc rdi
    mov esi, 1
    mov edx, 1
    call try_join
    dec rdi
776:
.endm

.macro find_descents
    vmovdqa64 zmm1, zmm25
    xor ecx, ecx
    mov r8d, -1
    xor r9d, r9d
.p2align 4
771:
    vmovdqa64 zmm0, [r15+rcx*8+CXC]
    valignq zmm2, zmm0, zmm1, 7
    vmovdqa64 zmm1, zmm0
    vpcmpgtq k1, zmm2, zmm0
    kmovb eax, k1
    lzcnt edi, eax
    xor edi, 31
    add edi, ecx
    tzcnt edx, eax
    lea edx, [rdx+rcx]
    cmovc edx, r8d
    cmovnc r9d, edi
    cmp edx, r8d
    cmovb r8d, edx
    add ecx, 8
    cmp ecx, r14d
    jb 771b
.endm

.macro one_swap mask, many
    tzcnt r8d, \mask
    lzcnt r9d, \mask
    xor r9d, 31
    cmp r8d, r9d
    jne \many
    mov edi, r8d
    mov rax, [r15+rdi*8+CXC-8]
    cmp rax, [r15+rdi*8+CXC+8]
    jg \many
    mov rax, [r15+rdi*8+CXC]
    cmp rax, [r15+rdi*8+CXC-16]
    jl \many
    mov esi, edi
    dec edi
    call node_point
    call cross
    joins_after_cross
.endm

.macro swap_bits
    rorx eax, ebx, 1
    xor eax, ebx
    shrx eax, eax, edi
    and eax, 1
    lea eax, [rax+rax*2]
    shlx eax, eax, edi
    xor ebx, eax
.endm

.macro close_owners n
    mov eax, edi
    lea ecx, [r14-\n]
771:
    cmp eax, ecx
    jae 772f
    mov edx, [r15+rax*4+OREC+4*\n]
    mov [r15+rax*4+OREC], edx
    inc eax
    jmp 771b
772:
.endm

.macro capacity reg, limit
    cmp \reg, \limit
    jae fail_capacity
.endm

.globl asmclip_create
fn asmclip_create
    push rbx
    mov eax, 9
    xor edi, edi
    mov esi, CTX_BYTES
    mov edx, 3
    mov r10d, 0x4022
    mov r8, -1
    xor r9d, r9d
    syscall
    cmp rax, -4096
    ja 1f
    mov rbx, rax
    mov rdi, rax
    mov eax, 28
    mov esi, CTX_BYTES
    mov edx, 15
    syscall
    mov rax, rbx
    pop rbx
    ret
1:
    xor eax, eax
    pop rbx
    ret
endfn asmclip_create

.globl asmclip_destroy
fn asmclip_destroy
    test rdi, rdi
    jz 1f
    mov eax, 11
    mov esi, CTX_BYTES
    syscall
1:
    ret
endfn asmclip_destroy

.globl asmclip_trim
fn asmclip_trim
    mov eax, [rdi+H_PTSEND]
    cmp eax, PTS+(256<<10)
    ja 1f
    mov eax, [rdi+H_OPSEND]
    cmp eax, OPS+(512<<10)
    ja 1f
    ret
1:
    mov dword ptr [rdi+H_OPSEND], 0
    mov dword ptr [rdi+H_CLEAN], 0
    add rdi, 4096
    mov esi, CTX_BYTES-4096
    mov edx, 4
    mov eax, 28
    syscall
    ret
endfn asmclip_trim

.macro enter_ctx
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov r15, rdi
    mov [r15+H_RSP], rsp
    mov [r15+H_REQ], rsi
.endm

fail_capacity:
    mov eax, 2
    jmp unwind
fail_sweep:
    mov eax, 1
unwind:
    mov rsp, [r15+H_RSP]
    mov [r15+H_STATUS], eax
    mov dword ptr [r15+H_NPATHS], 0
    mov dword ptr [r15+H_NTREE], 0
    mov qword ptr [r15+H_NPOINTS], 0
    jmp leave_ctx
finish_ok:
    xor eax, eax
    mov [r15+H_STATUS], eax
leave_ctx:
    lea rcx, [r15+OUTP]
    mov [r15+H_XY], rcx
    lea rcx, [r15+OUTC]
    mov [r15+H_COUNTS], rcx
    lea rcx, [r15+TREE]
    mov [r15+H_TREEPTR], rcx
    vzeroupper
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

fn init_job
    call init_load
endfn init_job
fn init_run
    vmovdqa ymm0, [rip+c_starts]
    vmovdqu [r15+H_MINCUR], ymm0
    mov dword ptr [r15+H_OPEN], 0
    mov dword ptr [r15+H_SPLITEND], SPLITS+8
    mov dword ptr [r15+H_NTREE], 0
    mov rax, [r15+H_REQ]
    mov eax, [rax+REQ_TREE]
    mov [r15+H_TREE], eax
    lea rax, [r15+OUTP]
    mov [r15+H_OUTPEND], rax
    lea rax, [r15+OUTC]
    mov [r15+H_OUTCEND], rax
    mov dword ptr [r15+H_COOL], 0
    mov dword ptr [r15+H_WAIT], 4
    cmp dword ptr [r15+H_CLEAN], 0
    mov dword ptr [r15+H_CLEAN], 0
    jne 1f
    mov rax, 0x7fffffffffffffff
    vpbroadcastq zmm0, rax
    vmovdqa64 [r15+CXC], zmm0
    vmovdqa64 [r15+BXC], zmm0
    inc rax
    vpbroadcastq zmm0, rax
    vmovdqa64 [r15+TYC], zmm0
    vmovdqa64 [r15+N1C], zmm0
    vmovdqa64 [r15+N2C], zmm0
    vpxor xmm0, xmm0, xmm0
    vmovdqa64 [r15+BYC], zmm0
    vmovdqa64 [r15+DXC], zmm0
    mov [r15+CXC-8], rax
    mov [r15+BXC-8], rax
    mov qword ptr [r15+BYC-8], 0
    mov qword ptr [r15+DXC-8], 0
    mov dword ptr [r15+H_HW], 0
    mov dword ptr [r15+OREC-4], 2
1:
    ret
endfn init_run

fn init_load
    mov dword ptr [r15+H_PTSEND], PTS
    mov dword ptr [r15+H_NMIN], MINS
    mov dword ptr [r15+H_NLOADS], 0
    lea rax, [r15+LOADS]
    mov [r15+H_LOADS], rax
    ret
endfn init_load

fn load_views
    push rax
    mov [r15+H_T0], rdi
    mov [r15+H_T1], rsi
1:
    cmp qword ptr [r15+H_T1], 0
    je 2f
    mov rax, [r15+H_T0]
    mov rsi, [rax]
    mov rdx, [rax+8]
    call load_path
    add qword ptr [r15+H_T0], 16
    dec qword ptr [r15+H_T1]
    jmp 1b
2:
    pop rax
    ret
endfn load_views

fn load_path
    test rdx, rdx
    jz 99f
    mov eax, [r15+H_PTSEND]
    lea rcx, [rdx*2+20]
    shl rcx, 4
    add rcx, rax
    capacity rcx, PTS+16*MAXN
    mov r11d, [r15+H_NMIN]
    mov rcx, rdx
    and rcx, -2
    shl rcx, 4
    lea rcx, [rcx+r11+64]
    capacity rcx, MINS+32*MAXM
    lea rdi, [r15+rax+16]
    shl rdx, 4
    add rdx, rsi
    mov r8, [rsi]
    mov r9, [rsi+8]
    xor r14d, r14d
1:
    lea rax, [rdx-16]
    cmp rax, rsi
    je 99f
    cmp [rax], r8
    jne 2f
    cmp [rax+8], r9
    jne 2f
    mov r14d, 1
    mov rdx, rax
    jmp 1b
2:
    mov r10, [rax+8]
    cmp r10, r9
    jne 3f
    sub rax, 16
    cmp rax, rsi
    jne 2b
    jmp 99f
3:
    setg al
    mov [rdi], r8
    mov [rdi+8], r9
    movzx r8d, al
    lea rcx, [rdi+16]
    add rsi, 16
    add r11, r15
    mov rbx, r11
    xor ebp, ebp
    mov r13d, [r15+H_TYPE]
    vmovdqa64 zmm4, [rip+c_oddlanes]
.Llp_enter:
    vpbroadcastq zmm3, r9
.p2align 5
.Llp_eight:
    lea rax, [rsi+128]
    cmp rax, rdx
    ja .Llp_tail
    vmovdqu64 zmm0, [rsi]
    vmovdqu64 zmm1, [rsi+64]
    vmovdqa64 zmm2, zmm4
    vpermi2q zmm2, zmm0, zmm1
    valignq zmm5, zmm2, zmm3, 7
    vpcmpeqq k1, zmm2, zmm5
    vpcmpgtq k2, zmm5, zmm2
    kortestb k1, k1
    jnz .Llp_slow
    vmovdqu64 [rcx], zmm0
    vmovdqu64 [rcx+64], zmm1
    kmovb eax, k2
    lea r10d, [rax+rax]
    or r10d, r8d
    xor r10d, eax
    mov r8d, eax
    shr r8d, 7
    vmovdqa64 zmm3, zmm2
    and r10d, 255
    jnz .Llp_turns
.Llp_eight_next:
    sub rsi, -128
    sub rcx, -128
    jmp .Llp_eight
.Llp_turns:
    tzcnt r9d, r10d
    mov r12d, r9d
    shl r12, 4
    add r12, rcx
    sub r12, r15
    sub r12, 16
    bt eax, r9d
    jc 1f
    cmp r11, rbx
    je 2f
    mov [r11-32+MMF], r12d
    blsr r10d, r10d
    jnz .Llp_turns
    jmp .Llp_eight_next
2:
    mov ebp, r12d
    blsr r10d, r10d
    jnz .Llp_turns
    jmp .Llp_eight_next
1:
    vpermilpd xmm6, [r15+r12], 1
    vmovupd [r11], xmm6
    mov [r11+MVB], r12d
    or r12d, r13d
    mov [r11+MVF], r12d
    mov r12d, [r11-32+MMF]
    mov [r11+MMB], r12d
    add r11, 32
    blsr r10d, r10d
    jnz .Llp_turns
    jmp .Llp_eight_next
.Llp_slow:
    mov r9, [rcx-8]
    lea r12, [rsi+128]
    jmp .Llp_one
.Llp_tail:
    mov r9, [rcx-8]
    mov r12, rdx
    cmp rsi, rdx
    jae .Llp_wrap
.Llp_one:
    mov rax, [rsi]
    mov r10, [rsi+8]
    add rsi, 16
    mov [rcx], rax
    mov [rcx+8], r10
    cmp r10, r9
    jg 3f
    jl 4f
    cmp rax, [rcx-16]
    je 2f
1:
    add rcx, 16
2:
    mov r9, r10
    cmp rsi, r12
    jb .Llp_one
    cmp rsi, rdx
    jb .Llp_enter
    jmp .Llp_wrap
3:
    test r8d, r8d
    jz 1b
    xor r8d, r8d
    lea rax, [rcx-16]
    sub rax, r15
    cmp r11, rbx
    je 31f
    mov [r11-32+MMF], eax
    jmp 1b
31:
    mov ebp, eax
    jmp 1b
4:
    test r8d, r8d
    jnz 1b
    mov r8d, 1
    lea rax, [rcx-16]
    sub rax, r15
    mov [r11+MY], r9
    mov r9, [rcx-16]
    mov [r11+MX], r9
    mov [r11+MVB], eax
    or eax, r13d
    mov [r11+MVF], eax
    mov eax, [r11-32+MMF]
    mov [r11+MMB], eax
    add r11, 32
    jmp 1b
.Llp_wrap:
    mov r10, [rdi+8]
    lea rax, [rcx-16]
    sub rax, r15
    cmp r10, r9
    jg 1f
    je 3f
    test r8d, r8d
    jnz 3f
    mov [r11+MY], r9
    mov r9, [rcx-16]
    mov [r11+MX], r9
    mov [r11+MVB], eax
    or eax, r13d
    mov [r11+MVF], eax
    mov eax, [r11-32+MMF]
    mov [r11+MMB], eax
    add r11, 32
    jmp 3f
1:
    test r8d, r8d
    jz 3f
    cmp r11, rbx
    je 2f
    mov [r11-32+MMF], eax
    jmp 3f
2:
    mov ebp, eax
3:
    mov rdx, rcx
    sub rdx, rdi
    mov eax, r14d
    shl eax, 4
    add rax, rdx
    cmp rax, 48
    jb 99f
    vmovdqu xmm0, [rdi]
    vmovdqu [rcx], xmm0
    test ebp, ebp
    jz 1f
    add ebp, edx
    mov [r11-32+MMF], ebp
1:
    mov eax, [r11-32+MMF]
    mov [rbx+MMB], eax
    mov eax, [rbx+MVB]
    lea esi, [rax+rdx]
    mov [rbx+MVB], esi
    sub r11, r15
    mov [r15+H_NMIN], r11d
    mov r8d, [r15+H_NLOADS]
    lea r9d, [r8+1]
    capacity r9d, MAXR
    mov [r15+H_NLOADS], r9d
    shl r8, 4
    mov r9, rdi
    sub r9, r15
    mov [r15+r8+LOADS], r9d
    mov r9d, edx
    shr r9d, 4
    mov [r15+r8+LOADS+4], r9d
    mov r9d, [r15+H_TYPE]
    mov [r15+r8+LOADS+8], r9d
    add rax, r15
    sub rax, rdi
    jnz 2f
    vmovdqu xmm0, [rcx-16]
    vmovdqu [rdi-16], xmm0
2:
    lea rdx, [rax+32]
    xor r8d, r8d
3:
    vmovdqu64 zmm0, [rdi+r8]
    vmovdqu64 [rcx+r8], zmm0
    add r8, 64
    cmp r8, rdx
    jb 3b
    lea rax, [rcx+rdx]
    sub rax, r15
    mov [r15+H_PTSEND], eax
99:
    ret
endfn load_path

.macro rec_before a, b, yes
    mov rax, [\a]
    cmp rax, [\b]
    jg \yes
    jne 771f
    mov rax, [\a+8]
    cmp rax, [\b+8]
    jl \yes
771:
.endm

fn insertion32
    lea rdx, [rsi+32]
1:
    cmp rdx, rdi
    jae 4f
    mov r8, [rdx]
    mov r9, [rdx+8]
    cmp r8, [rdx-32]
    jl 3f
    jg 2f
    cmp r9, [rdx-24]
    jge 3f
2:
    vmovdqu ymm0, [rdx]
    mov rcx, rdx
21:
    vmovdqu ymm1, [rcx-32]
    vmovdqu [rcx], ymm1
    sub rcx, 32
    cmp rcx, rsi
    jbe 22f
    cmp r8, [rcx-32]
    jl 22f
    jg 21b
    cmp r9, [rcx-24]
    jl 21b
22:
    vmovdqu [rcx], ymm0
3:
    add rdx, 32
    jmp 1b
4:
    ret
endfn insertion32

fn stable32
    mov rax, rdi
    sub rax, rsi
    cmp rax, 32*24
    ja 1f
    jmp insertion32
1:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    mov r12, rsi
    mov r13, rdi
    mov r14, rdx
    mov rbx, rsi
2:
    mov rsi, rbx
    lea rdi, [rbx+32*16]
    cmp rdi, r13
    cmova rdi, r13
    call insertion32
    add rbx, 32*16
    cmp rbx, r13
    jb 2b
    mov ebp, 32*16
3:
    mov rax, r13
    sub rax, r12
    cmp rbp, rax
    jae 9f
    xor ebx, ebx
4:
    lea rsi, [r12+rbx]
    lea r10, [rsi+rbp]
    cmp r10, r13
    cmova r10, r13
    mov rdi, r10
    lea r11, [r10+rbp]
    cmp r11, r13
    cmova r11, r13
    lea rdx, [r14+rbx]
5:
    cmp rsi, r10
    jae 7f
    cmp rdi, r11
    jae 6f
    rec_before rdi, rsi, 51f
6:
    vmovdqu ymm0, [rsi]
    vmovdqu [rdx], ymm0
    add rsi, 32
    add rdx, 32
    jmp 5b
51:
    vmovdqu ymm0, [rdi]
    vmovdqu [rdx], ymm0
    add rdi, 32
    add rdx, 32
    jmp 5b
7:
    cmp rdi, r11
    jb 51b
    lea rbx, [rbx+rbp*2]
    lea rax, [r12+rbx]
    cmp rax, r13
    jb 4b
    mov rcx, r13
    sub rcx, r12
    xor eax, eax
8:
    vmovdqu64 zmm0, [r14+rax]
    vmovdqu64 [r12+rax], zmm0
    add rax, 64
    cmp rax, rcx
    jb 8b
    add rbp, rbp
    jmp 3b
9:
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
endfn stable32

.macro swap32 a, b
    vmovdqu ymm0, [\a]
    vmovdqu ymm1, [\b]
    vmovdqu [\a], ymm1
    vmovdqu [\b], ymm0
.endm

fn intro32
    push rbx
    push rbp
1:
    mov rax, rdi
    sub rax, rsi
    cmp rax, 32*16
    jle 99f
    test ecx, ecx
    jz 90f
    dec ecx
    shr rax, 6
    shl rax, 5
    lea rbx, [rsi+rax]
    lea r10, [rsi+32]
    lea r11, [rdi-32]
    rec_before r10, rbx, 2f
    rec_before r10, r11, 4f
    rec_before rbx, r11, 5f
    jmp 3f
2:
    rec_before rbx, r11, 3f
    rec_before r10, r11, 5f
4:
    swap32 rsi, r10
    jmp 6f
3:
    swap32 rsi, rbx
    jmp 6f
5:
    swap32 rsi, r11
6:
    lea r10, [rsi+32]
    mov r11, rdi
    mov r8, [rsi]
    mov r9, [rsi+8]
7:
    cmp [r10], r8
    jl 72f
    jg 71f
    cmp [r10+8], r9
    jge 72f
71:
    add r10, 32
    jmp 7b
72:
    sub r11, 32
    cmp r8, [r11]
    jl 73f
    jg 72b
    cmp r9, [r11+8]
    jl 72b
73:
    cmp r10, r11
    jae 8f
    swap32 r10, r11
    add r10, 32
    jmp 7b
8:
    push rsi
    push r10
    push rcx
    mov rsi, r10
    call intro32
    pop rcx
    pop rdi
    pop rsi
    jmp 1b
90:
    call heap32
99:
    pop rbp
    pop rbx
    ret
endfn intro32

fn sift32
    mov r9, r8
    mov r10, r8
1:
    lea rax, [rcx-1]
    shr rax, 1
    cmp r10, rax
    jae 3f
    lea r10, [r10*2+2]
    mov r11, r10
    shl r11, 5
    add r11, rsi
    lea rdx, [r11-32]
    rec_before r11, rdx, 11f
    jmp 2f
11:
    dec r10
    sub r11, 32
2:
    mov rdx, r8
    shl rdx, 5
    vmovdqu ymm1, [r11]
    vmovdqu [rsi+rdx], ymm1
    mov r8, r10
    jmp 1b
3:
    test cl, 1
    jnz 4f
    lea rax, [rcx-2]
    shr rax, 1
    cmp r10, rax
    jne 4f
    lea r10, [r10*2+1]
    mov r11, r10
    shl r11, 5
    mov rdx, r8
    shl rdx, 5
    vmovdqu ymm1, [rsi+r11]
    vmovdqu [rsi+rdx], ymm1
    mov r8, r10
4:
    vmovdqu [r15+H_T0], ymm0
5:
    cmp r8, r9
    jbe 6f
    lea r10, [r8-1]
    shr r10, 1
    mov r11, r10
    shl r11, 5
    add r11, rsi
    lea rdx, [r15+H_T0]
    rec_before r11, rdx, 51f
    jmp 6f
51:
    mov rdx, r8
    shl rdx, 5
    vmovdqu ymm1, [r11]
    vmovdqu [rsi+rdx], ymm1
    mov r8, r10
    jmp 5b
6:
    shl r8, 5
    vmovdqu [rsi+r8], ymm0
    ret
endfn sift32

fn heap32
    mov rcx, rdi
    sub rcx, rsi
    shr rcx, 5
    lea rbx, [rcx-2]
    shr rbx, 1
1:
    mov r8, rbx
    mov rax, rbx
    shl rax, 5
    vmovdqu ymm0, [rsi+rax]
    call sift32
    dec rbx
    jns 1b
2:
    cmp rcx, 1
    jbe 3f
    dec rcx
    mov rax, rcx
    shl rax, 5
    vmovdqu ymm0, [rsi+rax]
    vmovdqu ymm1, [rsi]
    vmovdqu [rsi+rax], ymm1
    xor r8d, r8d
    call sift32
    jmp 2b
3:
    ret
endfn heap32

fn sort_nodes
    lea rsi, [r15+NODES]
    mov edi, [r15+H_NODEEND]
    add rdi, r15
    mov rax, rdi
    sub rax, rsi
    cmp rax, 32*16
    jbe insertion32
    shr rax, 5
    lzcnt rcx, rax
    xor ecx, 63
    add ecx, ecx
    push rsi
    push rdi
    call intro32
    pop rdi
    pop rsi
    jmp insertion32
endfn sort_nodes

fn add_op
    mov edx, [r15+rdi*4+OREC]
    mov r10d, edx
    and r10d, -2
    mov eax, [r15+r10+RPTS]
    mov ecx, [r15+rax+ONEXT]
    test dl, 1
    mov r11d, ecx
    cmovnz r11d, eax
    cmp [r15+r11+OX], r8
    je 2f
1:
    mov [r15+r12+OX], r8
    mov [r15+r12+OY], r9
    mov [r15+r12+ONEXT], ecx
    mov [r15+r12+OPREV], eax
    mov [r15+r12+OREC_], r10d
    mov dword ptr [r15+r12+OHORZ], 0
    mov [r15+rcx+OPREV], r12d
    mov [r15+rax+ONEXT], r12d
    test dl, 1
    cmovnz eax, r12d
    mov [r15+r10+RPTS], eax
    mov eax, r12d
    add r12d, 32
    capacity r12d, OPS+32*MAXN
    ret
2:
    cmp [r15+r11+OY], r9
    jne 1b
    mov eax, r11d
    ret
endfn add_op

fn add_min
    mov rax, rdi
1:
    mov edx, [r15+rax*4+OREC-4]
    dec rax
    test edx, edx
    jz 1b
    mov r10d, edx
    and edx, 1
    xor edx, ecx
    mov eax, [r15+H_RECEND]
    lea ecx, [rax+16]
    capacity ecx, RECS+16*MAXR
    mov [r15+H_RECEND], ecx
    lea ecx, [rax+rdx]
    mov [r15+rdi*4+OREC], ecx
    xor ecx, 1
    mov [r15+rdi*4+OREC+4], ecx
    mov [r15+rax+RPTS], r12d
    mov dword ptr [r15+rax+ROWN], 0
    mov dword ptr [r15+rax+RACT], 1
    mov [r15+r12+OX], r8
    mov [r15+r12+OY], r9
    mov [r15+r12+ONEXT], r12d
    mov [r15+r12+OPREV], r12d
    mov [r15+r12+OREC_], eax
    mov dword ptr [r15+r12+OHORZ], 0
    cmp dword ptr [r15+H_TREE], 0
    jne 3f
2:
    mov eax, r12d
    add r12d, 32
    capacity r12d, OPS+32*MAXN
    ret
3:
    and r10d, -16
    jz 2b
    mov ecx, [r15+r10+ROWN]
    call real_rec
    mov [r15+r10+ROWN], ecx
    mov [r15+rax+ROWN], r10d
    jmp 2b
endfn add_min

fn join_recs
    push rbx
    mov ebx, [r15+rdi*4+OREC]
    mov edx, [r15+rsi*4+OREC]
    mov ecx, ebx
    and ecx, 1
    and edx, -2
    or ecx, edx
    vpbroadcastd zmm0, ecx
    xor eax, eax
1:
    vpcmpeqd k1, zmm0, [r15+rax*4+OREC]
    kortestw k1, k1
    jnz 2f
    add rax, 16
    cmp rax, r14
    jb 1b
    jmp 3f
2:
    kmovw ecx, k1
    tzcnt ecx, ecx
    add rax, rcx
    cmp rax, r14
    jae 3f
    mov [r15+rax*4+OREC], ebx
3:
    mov dword ptr [r15+rdi*4+OREC], 0
    mov dword ptr [r15+rsi*4+OREC], 0
    mov eax, ebx
    and eax, -2
    mov r10d, [r15+rax+RPTS]
    mov r11d, [r15+rdx+RPTS]
    mov dword ptr [r15+rdx+RPTS], 0
    mov dword ptr [r15+rdx+RACT], 0
    cmp dword ptr [r15+H_TREE], 0
    jne 5f
    mov [r15+rdx+ROWN], eax
4:
    test bl, 1
    mov ecx, r10d
    cmovnz ecx, r11d
    mov [r15+rax+RPTS], ecx
    mov eax, [r15+r10+ONEXT]
    mov edx, [r15+r11+ONEXT]
    mov [r15+rdx+OPREV], r10d
    mov [r15+r10+ONEXT], edx
    mov [r15+r11+ONEXT], eax
    mov [r15+rax+OPREV], r11d
    pop rbx
    ret
5:
    xchg eax, edx
    call set_owner
    xchg eax, edx
    jmp 4b
endfn join_recs

fn set_owner
    push rcx
    mov ecx, [r15+rdx+ROWN]
    call real_rec
    mov [r15+rdx+ROWN], ecx
    mov ecx, edx
1:
    cmp ecx, eax
    je 2f
    mov ecx, [r15+rcx+ROWN]
    test ecx, ecx
    jnz 1b
    jmp 3f
2:
    mov ecx, [r15+rax+ROWN]
    mov [r15+rdx+ROWN], ecx
3:
    mov [r15+rax+ROWN], edx
    pop rcx
    test edx, edx
    ret
endfn set_owner

fn split
    push rdi
    mov eax, edi
    shl rax, 5
    lea rdx, [rdi-1]
    test dword ptr [r15+rax+COLD+META], M_JR
    cmovz rdi, rdx
    mov eax, edi
    shl rax, 5
    and dword ptr [r15+rax+COLD+META], ~M_JOIN
    and dword ptr [r15+rax+COLD+32+META], ~M_JOIN
    mov ecx, 1
    call add_min
    pop rdi
    ret
endfn split

fn add_max
    mov eax, edi
    shl rax, 5
    mov ecx, [r15+rax+COLD+META]
    or ecx, [r15+rax+COLD+32+META]
    test ecx, M_JOIN
    jnz 5f
1:
    mov ecx, [r15+rdi*4+OREC]
    xor ecx, [r15+rdi*4+OREC+4]
    test ecx, 1
    jz fail_sweep
    call add_op
    mov ecx, [r15+rdi*4+OREC]
    mov edx, [r15+rdi*4+OREC+4]
    and ecx, -2
    and edx, -2
    cmp ecx, edx
    jne 2f
    mov [r15+rcx+RPTS], eax
    cmp dword ptr [r15+H_TREE], 0
    jne 7f
    mov dword ptr [r15+rcx+RACT], 0
    mov qword ptr [r15+rdi*4+OREC], 0
    ret
7:
    mov rax, rdi
71:
    mov edx, [r15+rax*4+OREC-4]
    dec rax
    test edx, edx
    jz 71b
    mov eax, ecx
    and edx, -16
    jz 72f
    call set_owner
72:
    jnz 73f
    mov dword ptr [r15+rax+ROWN], 0
73:
    mov dword ptr [r15+rax+RACT], 0
    mov qword ptr [r15+rdi*4+OREC], 0
    mov ecx, [r15+rax+ROWN]
    test ecx, ecx
    jz 74f
    cmp dword ptr [r15+rcx+RACT], 0
    jne 74f
    call real_rec
    mov [r15+rax+ROWN], ecx
74:
    ret
2:
    jb 3f
    lea rsi, [rdi]
    inc rdi
    call join_recs
    dec rdi
    ret
3:
    lea rsi, [rdi+1]
    jmp join_recs
5:
    test dword ptr [r15+rax+COLD+META], M_JOIN
    jz 6f
    call split
6:
    mov eax, edi
    shl rax, 5
    test dword ptr [r15+rax+COLD+32+META], M_JOIN
    jz 1b
    inc rdi
    call split
    dec rdi
    jmp 1b
endfn add_max

.macro swap_columns
    mov eax, edi
    and eax, 7
    cmp eax, 7
    je 777f
    mov rcx, rdi
    and rcx, -8
    shl eax, 6
    lea rdx, [rip+c_swaps]
    vmovdqa64 zmm0, [rdx+rax]
    vpermq zmm1, zmm0, [r15+rcx*8+CXC]
    vpermq zmm2, zmm0, [r15+rcx*8+BXC]
    vpermq zmm3, zmm0, [r15+rcx*8+BYC]
    vpermq zmm4, zmm0, [r15+rcx*8+TYC]
    vpermq zmm7, zmm0, [r15+rcx*8+DXC]
    vpermq zmm8, zmm0, [r15+rcx*8+N1C]
    vpermq zmm9, zmm0, [r15+rcx*8+N2C]
    vmovdqa64 [r15+rcx*8+CXC], zmm1
    vmovdqa64 [r15+rcx*8+BXC], zmm2
    vmovdqa64 [r15+rcx*8+BYC], zmm3
    vmovdqa64 [r15+rcx*8+TYC], zmm4
    vmovdqa64 [r15+rcx*8+DXC], zmm7
    vmovdqa64 [r15+rcx*8+N1C], zmm8
    vmovdqa64 [r15+rcx*8+N2C], zmm9
    jmp 778f
777:
    vpermilpd xmm0, [r15+rdi*8+CXC], 1
    vpermilpd xmm1, [r15+rdi*8+BXC], 1
    vpermilpd xmm2, [r15+rdi*8+BYC], 1
    vpermilpd xmm3, [r15+rdi*8+TYC], 1
    vpermilpd xmm4, [r15+rdi*8+DXC], 1
    vpermilpd xmm7, [r15+rdi*8+N1C], 1
    vpermilpd xmm8, [r15+rdi*8+N2C], 1
    vmovupd [r15+rdi*8+N1C], xmm7
    vmovupd [r15+rdi*8+N2C], xmm8
    vmovupd [r15+rdi*8+CXC], xmm0
    vmovupd [r15+rdi*8+BXC], xmm1
    vmovupd [r15+rdi*8+BYC], xmm2
    vmovupd [r15+rdi*8+TYC], xmm3
    vmovupd [r15+rdi*8+DXC], xmm4
778:
    vmovdqu [rbx], ymm6
    vmovdqu [rbx+32], ymm5
.endm

.macro patch_pair a, b, dword
    vmovd xmm7, \a
    vmovd xmm8, \b
    vpbroadcastd ymm7, xmm7
    vpbroadcastd ymm8, xmm8
    vpblendd ymm5, ymm5, ymm7, \dword
    vpblendd ymm6, ymm6, ymm8, \dword
.endm

fn cross
    push rbx
    mov ebx, edi
    shl rbx, 5
    lea rbx, [r15+rbx+COLD]
    mov eax, [rbx+META]
    or eax, [rbx+32+META]
    test eax, M_JOIN
    jnz 90f
1:
    vmovdqu ymm5, [rbx]
    vmovdqu ymm6, [rbx+32]
    mov esi, [rbx+WDX]
    mov edx, [rbx+32+WDX]
    mov eax, [rbx+META]
    xor eax, [rbx+32+META]
    test al, 1
    jnz 20f
    mov eax, [rbx+WC]
    mov ecx, [rbx+32+WC]
    cmp dword ptr [r15+H_FILL], 0
    je 10f
    lea r10d, [rax+rdx]
    neg eax
    test r10d, r10d
    cmovnz eax, r10d
    mov r11d, ecx
    neg ecx
    sub r11d, esi
    cmovnz ecx, r11d
    patch_pair eax, ecx, 32
    jmp 30f
10:
    xchg eax, ecx
    patch_pair eax, ecx, 32
    jmp 30f
20:
    mov eax, [rbx+WC]
    mov ecx, [rbx+32+WC]
    cmp dword ptr [r15+H_FILL], 0
    je 21f
    add edx, [rbx+WC2]
    mov r10d, [rbx+32+WC2]
    sub r10d, esi
    patch_pair edx, r10d, 64
    jmp 30f
21:
    mov edx, [rbx+WC2]
    mov r10d, [rbx+32+WC2]
    xor edx, 1
    xor r10d, 1
    patch_pair edx, r10d, 64
30:
    cmp dword ptr [r15+H_SYM], 0
    je 31f
    mov r10d, eax
    neg r10d
    cmovns eax, r10d
    mov r11d, ecx
    neg r11d
    cmovns ecx, r11d
31:
    mov r10d, [r15+rdi*4+OREC]
    mov r11d, [r15+rdi*4+OREC+4]
    test r10d, r10d
    jz 50f
    test r11d, r11d
    jz 45f
    cmp eax, 1
    ja 41f
    cmp ecx, 1
    ja 41f
    mov eax, [rbx+META]
    xor eax, [rbx+32+META]
    test al, 1
    jz 40f
    cmp dword ptr [r15+H_OP], 3
    jne 41f
40:
    test r10b, 1
    jnz 42f
    xor r11d, r10d
    cmp r11d, 1
    jbe 42f
    call add_op
    inc rdi
    call add_op
    dec rdi
    jmp 71f
41:
    call add_max
    jmp 70f
42:
    call add_max
    xor ecx, ecx
    call add_min
    jmp 70f
45:
    cmp ecx, 1
    ja 70f
    call add_op
    jmp 71f
50:
    cmp eax, 1
    ja 70f
    test r11d, r11d
    jz 55f
    inc rdi
    call add_op
    dec rdi
    jmp 71f
55:
    cmp ecx, 1
    ja 70f
    mov r10d, [rbx+META]
    mov r11d, r10d
    xor r11d, [rbx+32+META]
    test r11b, 1
    jnz 60f
    and eax, ecx
    cmp eax, 1
    jne 70f
    mov eax, [rbx+WC2]
    mov ecx, [rbx+32+WC2]
    cmp dword ptr [r15+H_SYM], 0
    je 56f
    mov edx, eax
    neg edx
    cmovns eax, edx
    mov edx, ecx
    neg edx
    cmovns ecx, edx
56:
    mov edx, [r15+H_OP]
    cmp edx, 3
    je 60f
    cmp edx, 2
    je 58f
    cmp edx, 1
    jne 57f
    test r10b, 1
    jnz 58f
57:
    test eax, eax
    jg 70f
    test ecx, ecx
    jg 70f
    jmp 60f
58:
    test eax, eax
    jle 70f
    test ecx, ecx
    jle 70f
60:
    xor ecx, ecx
    call add_min
70:
    rol qword ptr [r15+rdi*4+OREC], 32
71:
    swap_columns
    pop rbx
    ret
90:
    test dword ptr [rbx+META], M_JOIN
    jz 91f
    call split
91:
    test dword ptr [rbx+32+META], M_JOIN
    jz 1b
    inc rdi
    call split
    dec rdi
    jmp 1b
endfn cross

fn join_pair
    mov ecx, [r15+rdi*4+OREC]
    mov edx, [r15+rdi*4+OREC+4]
    and ecx, -2
    and edx, -2
    cmp ecx, edx
    je 3f
    jb 2f
    mov rsi, rdi
    inc rdi
    call join_recs
    dec rdi
    jmp 4f
2:
    lea rsi, [rdi+1]
    call join_recs
    jmp 4f
3:
    call add_max
4:
    mov eax, edi
    shl rax, 5
    mov ecx, [r15+rax+COLD+META]
    mov edx, [r15+rax+COLD+32+META]
    and ecx, ~M_JOIN
    and edx, ~M_JOIN
    or ecx, M_JR
    or edx, M_JL
    mov [r15+rax+COLD+META], ecx
    mov [r15+rax+COLD+32+META], edx
    ret
endfn join_pair

fn try_join
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 9f
    cmp dword ptr [r15+rdi*4+OREC+4], 0
    je 9f
    mov rax, [r15+rdi*8+TYC]
    mov rcx, [r15+rdi*8+TYC+8]
    mov r10, [r15+rdi*8+BYC]
    mov r11, [r15+rdi*8+BYC+8]
    cmp rax, r10
    je 9f
    cmp rcx, r11
    je 9f
    cmp rax, rcx
    cmovl rax, rcx
    cmp r10, r11
    cmovl r10, r11
    add rax, 2
    cmp r9, rax
    jge 1f
    cmp r10, r9
    jg 9f
1:
    push rbx
    mov eax, esi
    xor eax, 1
    add rax, rdi
    lea rcx, [rdi+rsi]
    mov ebx, eax
    shl rbx, 5
    mov ebx, [r15+rbx+COLD+VTOP]
    mov r10d, ecx
    shl r10, 5
    mov r10d, [r15+r10+COLD+VTOP]
    test edx, edx
    jnz 3f
    mov rax, [r15+rdi*8+CXC]
    cmp rax, [r15+rdi*8+CXC+8]
    jne 8f
2:
    mov rax, r9
    sub rax, [r15+rbx+8]
    mov r11, [r15+r10]
    sub r11, r8
    imul r11
    mov rcx, rax
    mov r11, rdx
    mov rax, r8
    sub rax, [r15+rbx]
    mov rbx, [r15+r10+8]
    sub rbx, r9
    imul rbx
    cmp rax, rcx
    jne 8f
    cmp rdx, r11
    jne 8f
    pop rbx
    jmp join_pair
3:
    vmovq xmm0, [r15+rcx*8+BXC]
    vmovhps xmm0, xmm0, [r15+rcx*8+BYC]
    vmovq xmm1, r8
    vpinsrq xmm1, xmm1, r9, 1
    vpsubq xmm1, xmm1, xmm0
    vmovdqu xmm2, [r15+r10]
    vpsubq xmm2, xmm2, xmm0
    vcvtqq2pd xmm1, xmm1
    vcvtqq2pd xmm2, xmm2
    vpermilpd xmm3, xmm2, 1
    vmulpd xmm1, xmm1, xmm3
    vhsubpd xmm1, xmm1, xmm1
    vmulsd xmm1, xmm1, xmm1
    vmulpd xmm2, xmm2, xmm2
    vhaddpd xmm2, xmm2, xmm2
    vdivsd xmm1, xmm1, xmm2
    lea rax, [rip+c_tenth]
    mov ecx, esi
    vucomisd xmm1, [rax+rcx*8]
    ja 8f
    jmp 2b
8:
    pop rbx
9:
    ret
endfn try_join

.macro quick_right_rdi
    mov eax, edi
    shl eax, 5
    mov edx, [r15+rax+COLD+32+VTOP]
    mov ecx, [r15+rax+COLD+VTOP]
    mov rax, r8
    sub rax, [r15+rcx]
    mov r10, [r15+rdx+8]
    sub r10, r9
    imul rax, r10
    mov r11, r9
    sub r11, [r15+rcx+8]
    mov r10, [r15+rdx]
    sub r10, r8
    imul r11, r10
    cmp rax, r11
    jne 881f
    lea rax, [rdi+1]
    cmp rax, r14
    jae 881f
    mov esi, 1
    mov edx, 1
    call try_join
881:
.endm

fn trim
    push rbx
    mov ebx, edi
    shl rbx, 5
    lea rbx, [r15+rbx+COLD]
    movsxd rdx, dword ptr [rbx+DIR]
    mov eax, [rbx+VTOP]
    mov r10, [r15+rdi*8+TYC]
    xor ecx, ecx
1:
    lea r11, [r15+rax]
    cmp [r11+rdx+8], r10
    jne 3f
    cmp dword ptr [r15+H_PRES], 0
    je 2f
    mov rsi, [r11]
    cmp [r11+rdx], rsi
    setl cl
    cmp [r15+rdi*8+BXC], rsi
    setl sil
    cmp cl, sil
    jne 3f
2:
    add rax, rdx
    cmp eax, [rbx+VMAX]
    jne 1b
3:
    mov [rbx+VTOP], eax
    lea rcx, [rax+rdx]
    mov r10, [r15+rcx+8]
    add rcx, rdx
    mov rcx, [r15+rcx+8]
    mov [r15+rdi*8+N1C], r10
    mov [r15+rdi*8+N2C], rcx
    mov rcx, [r15+rax]
    mov rax, [rip+c_dblmax]
    mov rdx, rax
    btc rdx, 63
    cmp rcx, [r15+rdi*8+BXC]
    cmovg rax, rdx
    mov [r15+rdi*8+DXC], rax
    pop rbx
    ret
endfn trim

fn advance
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    movsxd rdx, dword ptr [r15+rcx+COLD+DIR]
    add rdx, rax
    mov [r15+rcx+COLD+VTOP], edx
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+rdx]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov r10, rdx
    sub r10, rax
    lea rax, [rdx+r10]
    add r10, rax
    mov rax, [r15+rax+8]
    mov r10, [r15+r10+8]
    mov [r15+rdi*8+N1C], rax
    mov [r15+rdi*8+N2C], r10
    mov r10, [r15+rdx+8]
    mov [r15+rdi*8+BXC], r8
    mov [r15+rdi*8+CXC], r8
    mov [r15+rdi*8+BYC], r9
    mov [r15+rdi*8+TYC], r10
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    vmovsd [r15+rdi*8+DXC], xmm3
    test dword ptr [r15+rcx+COLD+META], M_JOIN
    jnz 5f
1:
    mov r10, [r15+rdi*8+TYC]
    cmp r10, r9
    je trim
    cmp rbp, r10
    cmovl rbp, r10
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 9f
    cmp [r15+rdi*8+CXC-8], r8
    je 6f
2:
    quick_right_rdi
9:
    ret
5:
    call split
    jmp 1b
6:
    xor esi, esi
    xor edx, edx
    dec rdi
    push rax
    call try_join_left
    pop rax
    inc rdi
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 9b
    jmp 2b
endfn advance

fn try_join_left
    xor esi, esi
    jmp try_join
endfn try_join_left

.macro close_lanes1
    mov rax, rdi
    and rax, -8
    mov ecx, edi
    and ecx, 7
    mov edx, 255
    shlx edx, edx, ecx
    kmovb k5, edx
    lea rcx, [r15+rax*8]
    lea r10, [r15+r14*8+56]
    vmovdqa64 zmm0, [rcx+CXC]
    vmovdqa64 zmm1, [rcx+BXC]
    vmovdqa64 zmm2, [rcx+BYC]
    vmovdqa64 zmm3, [rcx+TYC]
    vmovdqa64 zmm4, [rcx+DXC]
    vmovdqa64 zmm5, [rcx+N1C]
    vmovdqa64 zmm6, [rcx+N2C]
    vmovdqa64 zmm8, [rcx+CXC+64]
    valignq zmm0{k5}, zmm8, zmm0, 1
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm9, [rcx+BXC+64]
    valignq zmm1{k5}, zmm9, zmm1, 1
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm10, [rcx+BYC+64]
    valignq zmm2{k5}, zmm10, zmm2, 1
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm11, [rcx+TYC+64]
    valignq zmm3{k5}, zmm11, zmm3, 1
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm12, [rcx+DXC+64]
    valignq zmm4{k5}, zmm12, zmm4, 1
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm13, [rcx+N1C+64]
    valignq zmm5{k5}, zmm13, zmm5, 1
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm14, [rcx+N2C+64]
    valignq zmm6{k5}, zmm14, zmm6, 1
    vmovdqa64 [rcx+N2C], zmm6
    add rcx, 64
    cmp rcx, r10
    jae 772f
771:
    vmovdqa64 zmm0, [rcx+CXC+64]
    valignq zmm8, zmm0, zmm8, 1
    vmovdqa64 [rcx+CXC], zmm8
    vmovdqa64 zmm1, [rcx+BXC+64]
    valignq zmm9, zmm1, zmm9, 1
    vmovdqa64 [rcx+BXC], zmm9
    vmovdqa64 zmm2, [rcx+BYC+64]
    valignq zmm10, zmm2, zmm10, 1
    vmovdqa64 [rcx+BYC], zmm10
    vmovdqa64 zmm3, [rcx+TYC+64]
    valignq zmm11, zmm3, zmm11, 1
    vmovdqa64 [rcx+TYC], zmm11
    vmovdqa64 zmm4, [rcx+DXC+64]
    valignq zmm12, zmm4, zmm12, 1
    vmovdqa64 [rcx+DXC], zmm12
    vmovdqa64 zmm5, [rcx+N1C+64]
    valignq zmm13, zmm5, zmm13, 1
    vmovdqa64 [rcx+N1C], zmm13
    vmovdqa64 zmm6, [rcx+N2C+64]
    valignq zmm14, zmm6, zmm14, 1
    vmovdqa64 [rcx+N2C], zmm14
    add rcx, 64
    cmp rcx, r10
    jae 772f
    vmovdqa64 zmm8, [rcx+CXC+64]
    valignq zmm0, zmm8, zmm0, 1
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm9, [rcx+BXC+64]
    valignq zmm1, zmm9, zmm1, 1
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm10, [rcx+BYC+64]
    valignq zmm2, zmm10, zmm2, 1
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm11, [rcx+TYC+64]
    valignq zmm3, zmm11, zmm3, 1
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm12, [rcx+DXC+64]
    valignq zmm4, zmm12, zmm4, 1
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm13, [rcx+N1C+64]
    valignq zmm5, zmm13, zmm5, 1
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm14, [rcx+N2C+64]
    valignq zmm6, zmm14, zmm6, 1
    vmovdqa64 [rcx+N2C], zmm6
    add rcx, 64
    cmp rcx, r10
    jb 771b
772:
    mov rax, rdi
    and rax, -16
    mov ecx, edi
    and ecx, 15
    mov edx, 65535
    shlx edx, edx, ecx
    kmovw k5, edx
    vmovdqa64 zmm0, [r15+rax*4+OREC]
    vmovdqa64 zmm1, [r15+rax*4+OREC+64]
    valignd zmm0{k5}, zmm1, zmm0, 1
    vmovdqa64 [r15+rax*4+OREC], zmm0
    add rax, 16
    cmp rax, r14
    jae 774f
773:
    vmovdqa64 zmm0, [r15+rax*4+OREC+64]
    valignd zmm1, zmm0, zmm1, 1
    vmovdqa64 [r15+rax*4+OREC], zmm1
    vmovdqa64 zmm1, zmm0
    add rax, 16
    cmp rax, r14
    jb 773b
774:
.endm

.macro close_lanes2
    mov rax, rdi
    and rax, -8
    mov ecx, edi
    and ecx, 7
    mov edx, 255
    shlx edx, edx, ecx
    kmovb k5, edx
    lea rcx, [r15+rax*8]
    lea r10, [r15+r14*8+48]
    vmovdqa64 zmm0, [rcx+CXC]
    vmovdqa64 zmm1, [rcx+BXC]
    vmovdqa64 zmm2, [rcx+BYC]
    vmovdqa64 zmm3, [rcx+TYC]
    vmovdqa64 zmm4, [rcx+DXC]
    vmovdqa64 zmm5, [rcx+N1C]
    vmovdqa64 zmm6, [rcx+N2C]
    vmovdqa64 zmm8, [rcx+CXC+64]
    valignq zmm0{k5}, zmm8, zmm0, 2
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm9, [rcx+BXC+64]
    valignq zmm1{k5}, zmm9, zmm1, 2
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm10, [rcx+BYC+64]
    valignq zmm2{k5}, zmm10, zmm2, 2
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm11, [rcx+TYC+64]
    valignq zmm3{k5}, zmm11, zmm3, 2
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm12, [rcx+DXC+64]
    valignq zmm4{k5}, zmm12, zmm4, 2
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm13, [rcx+N1C+64]
    valignq zmm5{k5}, zmm13, zmm5, 2
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm14, [rcx+N2C+64]
    valignq zmm6{k5}, zmm14, zmm6, 2
    vmovdqa64 [rcx+N2C], zmm6
    add rcx, 64
    cmp rcx, r10
    jae 772f
771:
    vmovdqa64 zmm0, [rcx+CXC+64]
    valignq zmm8, zmm0, zmm8, 2
    vmovdqa64 [rcx+CXC], zmm8
    vmovdqa64 zmm1, [rcx+BXC+64]
    valignq zmm9, zmm1, zmm9, 2
    vmovdqa64 [rcx+BXC], zmm9
    vmovdqa64 zmm2, [rcx+BYC+64]
    valignq zmm10, zmm2, zmm10, 2
    vmovdqa64 [rcx+BYC], zmm10
    vmovdqa64 zmm3, [rcx+TYC+64]
    valignq zmm11, zmm3, zmm11, 2
    vmovdqa64 [rcx+TYC], zmm11
    vmovdqa64 zmm4, [rcx+DXC+64]
    valignq zmm12, zmm4, zmm12, 2
    vmovdqa64 [rcx+DXC], zmm12
    vmovdqa64 zmm5, [rcx+N1C+64]
    valignq zmm13, zmm5, zmm13, 2
    vmovdqa64 [rcx+N1C], zmm13
    vmovdqa64 zmm6, [rcx+N2C+64]
    valignq zmm14, zmm6, zmm14, 2
    vmovdqa64 [rcx+N2C], zmm14
    add rcx, 64
    cmp rcx, r10
    jae 772f
    vmovdqa64 zmm8, [rcx+CXC+64]
    valignq zmm0, zmm8, zmm0, 2
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm9, [rcx+BXC+64]
    valignq zmm1, zmm9, zmm1, 2
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm10, [rcx+BYC+64]
    valignq zmm2, zmm10, zmm2, 2
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm11, [rcx+TYC+64]
    valignq zmm3, zmm11, zmm3, 2
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm12, [rcx+DXC+64]
    valignq zmm4, zmm12, zmm4, 2
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm13, [rcx+N1C+64]
    valignq zmm5, zmm13, zmm5, 2
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm14, [rcx+N2C+64]
    valignq zmm6, zmm14, zmm6, 2
    vmovdqa64 [rcx+N2C], zmm6
    add rcx, 64
    cmp rcx, r10
    jb 771b
772:
    mov rax, rdi
    and rax, -16
    mov ecx, edi
    and ecx, 15
    mov edx, 65535
    shlx edx, edx, ecx
    kmovw k5, edx
    vmovdqa64 zmm0, [r15+rax*4+OREC]
    vmovdqa64 zmm1, [r15+rax*4+OREC+64]
    valignd zmm0{k5}, zmm1, zmm0, 2
    vmovdqa64 [r15+rax*4+OREC], zmm0
    add rax, 16
    cmp rax, r14
    jae 774f
773:
    vmovdqa64 zmm0, [r15+rax*4+OREC+64]
    valignd zmm1, zmm0, zmm1, 2
    vmovdqa64 [r15+rax*4+OREC], zmm1
    vmovdqa64 zmm1, zmm0
    add rax, 16
    cmp rax, r14
    jb 773b
774:
.endm

.macro part_lanes1
    lea rcx, [r14+8]
    and rcx, -8
    lea rcx, [r15+rcx*8]
    mov r10, rdi
    and r10, -8
    lea r10, [r15+r10*8]
    mov eax, edi
    and eax, 7
    mov edx, 255
    shlx edx, edx, eax
    kmovb k5, edx
    mov edx, 1
    shlx edx, edx, eax
    kmovb k4, edx
    vmovdqa64 zmm0, [rcx+CXC]
    vmovdqa64 zmm1, [rcx+BXC]
    vmovdqa64 zmm2, [rcx+BYC]
    vmovdqa64 zmm3, [rcx+TYC]
    vmovdqa64 zmm4, [rcx+DXC]
    vmovdqa64 zmm5, [rcx+N1C]
    vmovdqa64 zmm6, [rcx+N2C]
    cmp rcx, r10
    je 772f
771:
    vmovdqa64 zmm7, [rcx+CXC-64]
    valignq zmm0, zmm0, zmm7, 7
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm0, zmm7
    vmovdqa64 zmm7, [rcx+BXC-64]
    valignq zmm1, zmm1, zmm7, 7
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm1, zmm7
    vmovdqa64 zmm7, [rcx+BYC-64]
    valignq zmm2, zmm2, zmm7, 7
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm2, zmm7
    vmovdqa64 zmm7, [rcx+TYC-64]
    valignq zmm3, zmm3, zmm7, 7
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm3, zmm7
    vmovdqa64 zmm7, [rcx+DXC-64]
    valignq zmm4, zmm4, zmm7, 7
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm4, zmm7
    vmovdqa64 zmm7, [rcx+N1C-64]
    valignq zmm5, zmm5, zmm7, 7
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm5, zmm7
    vmovdqa64 zmm7, [rcx+N2C-64]
    valignq zmm6, zmm6, zmm7, 7
    vmovdqa64 [rcx+N2C], zmm6
    vmovdqa64 zmm6, zmm7
    sub rcx, 64
    cmp rcx, r10
    jne 771b
772:
    vmovdqa64 zmm7, [rcx+CXC-64]
    valignq zmm0{k5}, zmm0, zmm7, 7
    vpexpandq zmm0{k4}, zmm14
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm7, [rcx+BXC-64]
    valignq zmm1{k5}, zmm1, zmm7, 7
    vpexpandq zmm1{k4}, zmm14
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm7, [rcx+BYC-64]
    valignq zmm2{k5}, zmm2, zmm7, 7
    vpexpandq zmm2{k4}, zmm15
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm7, [rcx+TYC-64]
    valignq zmm3{k5}, zmm3, zmm7, 7
    vpexpandq zmm3{k4}, zmm10
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm7, [rcx+DXC-64]
    valignq zmm4{k5}, zmm4, zmm7, 7
    vpexpandq zmm4{k4}, zmm11
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm7, [rcx+N1C-64]
    valignq zmm5{k5}, zmm5, zmm7, 7
    vpexpandq zmm5{k4}, zmm12
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm7, [rcx+N2C-64]
    valignq zmm6{k5}, zmm6, zmm7, 7
    vpexpandq zmm6{k4}, zmm13
    vmovdqa64 [rcx+N2C], zmm6
    lea rcx, [r14+0]
    and rcx, -16
    mov r10, rdi
    and r10, -16
    mov eax, edi
    and eax, 15
    mov edx, 65535
    shlx edx, edx, eax
    kmovw k5, edx
    mov edx, 1
    shlx edx, edx, eax
    kmovw k4, edx
    vmovdqa64 zmm0, [r15+rcx*4+OREC]
    cmp rcx, r10
    je 774f
773:
    vmovdqa64 zmm7, [r15+rcx*4+OREC-64]
    valignd zmm0, zmm0, zmm7, 15
    vmovdqa64 [r15+rcx*4+OREC], zmm0
    vmovdqa64 zmm0, zmm7
    sub rcx, 16
    cmp rcx, r10
    jne 773b
774:
    vmovdqa64 zmm7, [r15+rcx*4+OREC-64]
    valignd zmm0{k5}, zmm0, zmm7, 15
    vpxord zmm0{k4}, zmm0, zmm0
    vmovdqa64 [r15+rcx*4+OREC], zmm0
.endm

.macro part_lanes2
    lea rcx, [r14+9]
    and rcx, -8
    lea rcx, [r15+rcx*8]
    mov r10, rdi
    and r10, -8
    lea r10, [r15+r10*8]
    mov eax, edi
    and eax, 7
    mov edx, 255
    shlx edx, edx, eax
    kmovb k5, edx
    mov edx, 3
    shlx edx, edx, eax
    kmovb k4, edx
    vmovdqa64 zmm0, [rcx+CXC]
    vmovdqa64 zmm1, [rcx+BXC]
    vmovdqa64 zmm2, [rcx+BYC]
    vmovdqa64 zmm3, [rcx+TYC]
    vmovdqa64 zmm4, [rcx+DXC]
    vmovdqa64 zmm5, [rcx+N1C]
    vmovdqa64 zmm6, [rcx+N2C]
    cmp rcx, r10
    je 772f
771:
    vmovdqa64 zmm7, [rcx+CXC-64]
    valignq zmm0, zmm0, zmm7, 6
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm0, zmm7
    vmovdqa64 zmm7, [rcx+BXC-64]
    valignq zmm1, zmm1, zmm7, 6
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm1, zmm7
    vmovdqa64 zmm7, [rcx+BYC-64]
    valignq zmm2, zmm2, zmm7, 6
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm2, zmm7
    vmovdqa64 zmm7, [rcx+TYC-64]
    valignq zmm3, zmm3, zmm7, 6
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm3, zmm7
    vmovdqa64 zmm7, [rcx+DXC-64]
    valignq zmm4, zmm4, zmm7, 6
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm4, zmm7
    vmovdqa64 zmm7, [rcx+N1C-64]
    valignq zmm5, zmm5, zmm7, 6
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm5, zmm7
    vmovdqa64 zmm7, [rcx+N2C-64]
    valignq zmm6, zmm6, zmm7, 6
    vmovdqa64 [rcx+N2C], zmm6
    vmovdqa64 zmm6, zmm7
    sub rcx, 64
    cmp rcx, r10
    jne 771b
772:
    vmovdqa64 zmm7, [rcx+CXC-64]
    valignq zmm0{k5}, zmm0, zmm7, 6
    vpexpandq zmm0{k4}, zmm14
    vmovdqa64 [rcx+CXC], zmm0
    vmovdqa64 zmm7, [rcx+BXC-64]
    valignq zmm1{k5}, zmm1, zmm7, 6
    vpexpandq zmm1{k4}, zmm14
    vmovdqa64 [rcx+BXC], zmm1
    vmovdqa64 zmm7, [rcx+BYC-64]
    valignq zmm2{k5}, zmm2, zmm7, 6
    vpexpandq zmm2{k4}, zmm15
    vmovdqa64 [rcx+BYC], zmm2
    vmovdqa64 zmm7, [rcx+TYC-64]
    valignq zmm3{k5}, zmm3, zmm7, 6
    vpexpandq zmm3{k4}, zmm10
    vmovdqa64 [rcx+TYC], zmm3
    vmovdqa64 zmm7, [rcx+DXC-64]
    valignq zmm4{k5}, zmm4, zmm7, 6
    vpexpandq zmm4{k4}, zmm11
    vmovdqa64 [rcx+DXC], zmm4
    vmovdqa64 zmm7, [rcx+N1C-64]
    valignq zmm5{k5}, zmm5, zmm7, 6
    vpexpandq zmm5{k4}, zmm12
    vmovdqa64 [rcx+N1C], zmm5
    vmovdqa64 zmm7, [rcx+N2C-64]
    valignq zmm6{k5}, zmm6, zmm7, 6
    vpexpandq zmm6{k4}, zmm13
    vmovdqa64 [rcx+N2C], zmm6
    lea rcx, [r14+1]
    and rcx, -16
    mov r10, rdi
    and r10, -16
    mov eax, edi
    and eax, 15
    mov edx, 65535
    shlx edx, edx, eax
    kmovw k5, edx
    mov edx, 3
    shlx edx, edx, eax
    kmovw k4, edx
    vmovdqa64 zmm0, [r15+rcx*4+OREC]
    cmp rcx, r10
    je 774f
773:
    vmovdqa64 zmm7, [r15+rcx*4+OREC-64]
    valignd zmm0, zmm0, zmm7, 14
    vmovdqa64 [r15+rcx*4+OREC], zmm0
    vmovdqa64 zmm0, zmm7
    sub rcx, 16
    cmp rcx, r10
    jne 773b
774:
    vmovdqa64 zmm7, [r15+rcx*4+OREC-64]
    valignd zmm0{k5}, zmm0, zmm7, 14
    vpxord zmm0{k4}, zmm0, zmm0
    vmovdqa64 [r15+rcx*4+OREC], zmm0
.endm

fn erase_small
    mov edx, 3
    shlx edx, edx, edi
    not edx
    kmovb k5, edx
    mov eax, edi
    shl eax, 5
    vmovdqu64 zmm0, [r15+rax+COLD+64]
    vmovdqu64 zmm1, [r15+rax+COLD+128]
    vmovdqu64 zmm2, [r15+rax+COLD+192]
    vmovdqu64 [r15+rax+COLD], zmm0
    vmovdqu64 [r15+rax+COLD+64], zmm1
    vmovdqu64 [r15+rax+COLD+128], zmm2
    vmovdqa64 zmm1, [r15+CXC]
    vmovdqa64 zmm2, [r15+BXC]
    vmovdqa64 zmm3, [r15+BYC]
    vmovdqa64 zmm4, [r15+TYC]
    vmovdqa64 zmm5, [r15+DXC]
    vmovdqa64 zmm6, [r15+N1C]
    vmovdqa64 zmm7, [r15+N2C]
    vmovdqa64 zmm0, zmm24
    vpcompressq zmm0{k5}, zmm1
    vmovdqa64 zmm1, zmm24
    vpcompressq zmm1{k5}, zmm2
    vmovdqa64 [r15+CXC], zmm0
    vmovdqa64 [r15+BXC], zmm1
    vpxor xmm0, xmm0, xmm0
    vpcompressq zmm0{k5}, zmm3
    vpxor xmm1, xmm1, xmm1
    vcompresspd zmm1{k5}, zmm5
    vmovdqa64 [r15+BYC], zmm0
    vmovdqa64 [r15+DXC], zmm1
    vmovdqa64 zmm0, zmm25
    vpcompressq zmm0{k5}, zmm4
    vmovdqa64 zmm1, zmm25
    vpcompressq zmm1{k5}, zmm6
    vmovdqa64 zmm2, zmm25
    vpcompressq zmm2{k5}, zmm7
    vmovdqa64 [r15+TYC], zmm0
    vmovdqa64 [r15+N1C], zmm1
    vmovdqa64 [r15+N2C], zmm2
    close_owners 2
    sub r14, 2
    ret
endfn erase_small

fn erase2
    cmp r14, 8
    jbe erase_small
    close_lanes2
    mov rax, rdi
    shl rax, 5
    mov rcx, r14
    shl rcx, 5
    sub rcx, 64
    test eax, 32
    jz 1f
    vmovdqa ymm0, [r15+rax+COLD+64]
    vmovdqa [r15+rax+COLD], ymm0
    add rax, 32
1:
    cmp rax, rcx
    jae 3f
2:
    vmovdqa64 zmm0, [r15+rax+COLD+64]
    vmovdqa64 [r15+rax+COLD], zmm0
    add rax, 64
    cmp rax, rcx
    jb 2b
3:
    sub r14, 2
    ret
endfn erase2

fn open2
    part_lanes2
    lea rax, [r14-1]
    and rax, -2
    shl rax, 5
    mov rdx, rdi
    shl rdx, 5
    cmp rax, rdx
    jl 2f
1:
    vmovdqa64 zmm0, [r15+rax+COLD]
    vmovdqa64 [r15+rax+COLD+64], zmm0
    sub rax, 64
    cmp rax, rdx
    jge 1b
2:
    test edx, 32
    jz 3f
    vmovdqa ymm0, [r15+rdx+COLD]
    vmovdqa [r15+rdx+COLD+64], ymm0
3:
    add r14, 2
    capacity r14, MAXK-16
    ret
endfn open2

fn order_tie
    push rbx
    push rbp
    push r12
    mov ebx, edi
    shl rbx, 5
    lea rbx, [r15+rbx+COLD]
    mov ebp, [rbx+VTOP]
    add rbp, r15
    mov r12d, [rsi+VTOP]
    add r12, r15
    cross128 [rbp], [rbp+8], r8, r9, [r12], [r12+8]
    mov rcx, rax
    or rcx, rdx
    jz 1f
    test rdx, rdx
    js 80f
    jmp 90f
1:
    mov eax, [rbx+VTOP]
    cmp eax, [rbx+VMAX]
    je 2f
    mov rax, [rbp+8]
    cmp rax, [r12+8]
    jle 2f
    movsxd rbx, dword ptr [rbx+DIR]
    add rbx, rbp
    cross128 r8, r9, [rbp], [rbp+8], [rbx], [rbx+8]
    mov rcx, rax
    or rcx, rdx
    jz 80f
    test rdx, rdx
    js 80f
    jmp 90f
2:
    mov eax, [rsi+VTOP]
    cmp eax, [rsi+VMAX]
    je 3f
    mov rax, [r12+8]
    cmp rax, [rbp+8]
    jle 3f
    movsxd rbx, dword ptr [rsi+DIR]
    add rbx, r12
    cross128 r8, r9, [r12], [r12+8], [rbx], [rbx+8]
    test rdx, rdx
    jns 80f
    jmp 90f
3:
    cmp [r15+rdi*8+BYC], r9
    jne 70f
    mov eax, [rbx+EID]
    and eax, -32
    cmp [r15+rax+MY], r9
    jne 70f
    mov eax, [rbx+META]
    xor eax, [rsi+META]
    test eax, M_LEFT
    jnz 70f
    movsxd rax, dword ptr [rbx+DIR]
    add rax, rax
    mov rbx, rbp
    sub rbx, rax
    push rdi
    push rsi
    mov rsi, [r15+rdi*8+BXC]
    mov rdi, [r15+rdi*8+BYC]
    cross128 [rbx], [rbx+8], rsi, rdi, [rbp], [rbp+8]
    pop rsi
    pop rdi
    or rax, rdx
    jz 80f
    movsxd rax, dword ptr [rsi+DIR]
    add rax, rax
    mov rbp, r12
    sub rbp, rax
    cross128 [rbx], [rbx+8], r8, r9, [rbp], [rbp+8]
    xor ecx, ecx
    or rax, rdx
    setnz cl
    shr rdx, 63
    xor edx, 1
    and ecx, edx
    mov eax, [rsi+META]
    shr eax, 1
    and eax, 1
    cmp eax, ecx
    je 80f
    jmp 90f
70:
    test dword ptr [rsi+META], M_LEFT
    jz 90f
80:
    mov eax, 1
    jmp 99f
90:
    xor eax, eax
99:
    pop r12
    pop rbp
    pop rbx
    test eax, eax
    ret
endfn order_tie

fn push_horz
    mov eax, edi
    shl rax, 5
    mov eax, [r15+rax+COLD+EID]
    mov ecx, [r15+H_STACKN]
    mov [r15+rcx*4+STACK], eax
    inc ecx
    mov [r15+H_STACKN], ecx
    capacity ecx, MAXK
    ret
endfn push_horz

fn insert_pair
    cmp r14, 6
    ja 9f
    mov eax, 3
    shlx eax, eax, edi
    kmovb k5, eax
    knotb k6, k5
    vpexpandq zmm0{k6}{z}, [r15+CXC]
    vpexpandq zmm1{k6}{z}, [r15+BXC]
    vpexpandq zmm2{k6}{z}, [r15+BYC]
    vpexpandq zmm3{k6}{z}, [r15+TYC]
    vpexpandq zmm4{k6}{z}, [r15+DXC]
    vpexpandq zmm5{k6}{z}, [r15+N1C]
    vpexpandq zmm6{k6}{z}, [r15+N2C]
    vpexpandq zmm0{k5}, zmm14
    vpexpandq zmm1{k5}, zmm14
    vpexpandq zmm2{k5}, zmm15
    vpexpandq zmm3{k5}, zmm10
    vpexpandq zmm4{k5}, zmm11
    vpexpandq zmm5{k5}, zmm12
    vpexpandq zmm6{k5}, zmm13
    vmovdqa64 [r15+CXC], zmm0
    vmovdqa64 [r15+BXC], zmm1
    vmovdqa64 [r15+BYC], zmm2
    vmovdqa64 [r15+TYC], zmm3
    vmovdqa64 [r15+DXC], zmm4
    vmovdqa64 [r15+N1C], zmm5
    vmovdqa64 [r15+N2C], zmm6
    vmovdqa64 [r15+CXC+64], zmm24
    vmovdqa64 [r15+BXC+64], zmm24
    vmovdqa64 [r15+BYC+64], zmm26
    vmovdqa64 [r15+DXC+64], zmm26
    vmovdqa64 [r15+TYC+64], zmm25
    vmovdqa64 [r15+N1C+64], zmm25
    vmovdqa64 [r15+N2C+64], zmm25
    vpexpandd ymm0{k6}{z}, [r15+OREC]
    vmovdqu [r15+OREC], ymm0
    mov eax, edi
    shl rax, 5
    vmovdqu64 zmm0, [r15+rax+COLD]
    vmovdqu64 zmm1, [r15+rax+COLD+64]
    vmovdqu64 zmm2, [r15+rax+COLD+128]
    vmovdqu64 [r15+rax+COLD+64], zmm0
    vmovdqu64 [r15+rax+COLD+128], zmm1
    vmovdqu64 [r15+rax+COLD+192], zmm2
    add r14, 2
    ret
9:
    call open2
    mov eax, edi
    and eax, 7
    cmp eax, 7
    jne 91f
    vmovdqu [r15+rdi*8+CXC], xmm14
    vmovdqu [r15+rdi*8+BXC], xmm14
    vmovdqu [r15+rdi*8+BYC], xmm15
    vmovdqu [r15+rdi*8+TYC], xmm10
    vmovdqu [r15+rdi*8+DXC], xmm11
    vmovdqu [r15+rdi*8+N1C], xmm12
    vmovdqu [r15+rdi*8+N2C], xmm13
91:
    mov qword ptr [r15+rdi*4+OREC], 0
    mov eax, edi
    shl rax, 5
    ret
endfn insert_pair

fn insert_minima
    push rbx
    push rax
.Lim_next:
    mov ecx, [r15+H_MINCUR]
    cmp [r15+rcx+MY], r13
    jne .Lim_done
    lea eax, [rcx+32]
    mov [r15+H_MINCUR], eax
    lea rsi, [r15+rcx]
    mov r8, [rsi+MX]
    mov r9, r13
    mov eax, [rsi+MVF]
    mov edx, eax
    and edx, 1
    mov [r15+H_TYPE], edx
    and eax, -16
    vmovdqu xmm0, [r15+rax]
    mov edx, [rsi+MVB]
    vmovdqu xmm1, [r15+rdx-16]
    vmovdqu xmm2, [r15+rax+16]
    vpsubq xmm3, xmm1, xmm0
    vpsubq xmm4, xmm2, xmm0
    vcvtqq2pd xmm3, xmm3
    vcvtqq2pd xmm4, xmm4
    vunpckhpd xmm5, xmm3, xmm3
    vunpckhpd xmm6, xmm4, xmm4
    vdivsd xmm3, xmm3, xmm5
    vdivsd xmm4, xmm4, xmm6
    mov r10, [r15+rdx-8]
    mov r11, [r15+rax+24]
    cmp r10, r13
    jne 1f
    vmovsd xmm3, [rip+c_dblmax]
    cmp [r15+rdx-16], r8
    jle 1f
    vxorpd xmm5, xmm5, xmm5
    vsubsd xmm3, xmm5, xmm3
1:
    sub edx, 16
    add eax, 16
    mov edi, [rsi+MMB]
    mov ebx, [rsi+MMF]
    mov esi, -16
    vucomisd xmm4, xmm3
    jbe 2f
    xchg eax, edx
    xchg edi, ebx
    xchg r10, r11
    vmovapd xmm5, xmm3
    vmovapd xmm3, xmm4
    vmovapd xmm4, xmm5
    neg esi
2:
    mov [r15+H_NEWL+VTOP], edx
    mov [r15+H_NEWL+VMAX], edi
    mov [r15+H_NEWL+EID], ecx
    mov [r15+H_NEWL+DIR], esi
    mov [r15+H_NEWR+VTOP], eax
    mov [r15+H_NEWR+VMAX], ebx
    or ecx, 1
    mov [r15+H_NEWR+EID], ecx
    neg esi
    mov [r15+H_NEWR+DIR], esi
    sar esi, 4
    imul esi, [r15+H_SIGN]
    mov [r15+H_NEWR+WDX], esi
    neg esi
    mov [r15+H_NEWL+WDX], esi
    mov eax, [r15+H_TYPE]
    mov [r15+H_NEWR+META], eax
    or eax, M_LEFT
    mov [r15+H_NEWL+META], eax
    vmovq xmm10, r10
    vpinsrq xmm10, xmm10, r11, 1
    vunpcklpd xmm11, xmm3, xmm4
    vpbroadcastq zmm0, r8
    xor edi, edi
3:
    vpcmpleq k1, zmm0, [r15+rdi*8+CXC]
    kortestb k1, k1
    jnz 4f
    add rdi, 8
    jmp 3b
4:
    kmovb eax, k1
    tzcnt eax, eax
    add rdi, rax
5:
    cmp rdi, r14
    jae 6f
    cmp [r15+rdi*8+CXC], r8
    jl 51f
    jg 6f
    lea rsi, [r15+H_NEWL]
    call order_tie
    jz 6f
51:
    inc rdi
    jmp 5b
6:
    test rdi, rdi
    jz 7f
    mov eax, edi
    shl rax, 5
    test dword ptr [r15+rax+COLD-32+META], M_JR
    jz 7f
    inc rdi
7:
    mov esi, [r15+H_NEWL+WDX]
    mov r10d, [r15+H_TYPE]
    xor ecx, ecx
    xor edx, edx
    mov eax, edi
    shl rax, 5
    lea rax, [r15+rax+COLD]
    lea r11, [r15+COLD]
    xor ebx, ebx
8:
    cmp rax, r11
    je 85f
    sub rax, 32
    mov ecx, [rax+META]
    xor ecx, r10d
    test cl, 1
    jz 81f
    add edx, [rax+WDX]
    inc ebx
    jmp 8b
81:
    cmp dword ptr [r15+H_FILL], 0
    je 84f
    add edx, [rax+WC2]
    mov ecx, [rax+WC]
    mov ebx, [rax+WDX]
    mov eax, ecx
    imul eax, ebx
    test eax, eax
    jns 83f
    lea eax, [rcx+1]
    cmp eax, 2
    ja 83f
    mov ecx, esi
    jmp 86f
83:
    xor ebx, esi
    lea eax, [rcx+rsi]
    test ebx, ebx
    cmovns ecx, eax
    jmp 86f
84:
    add ebx, [rax+WC2]
85:
    mov ecx, esi
    cmp dword ptr [r15+H_FILL], 0
    jne 86f
    mov edx, ebx
    and edx, 1
86:
    mov [r15+H_NEWL+WC], ecx
    mov [r15+H_NEWR+WC], ecx
    mov [r15+H_NEWL+WC2], edx
    mov [r15+H_NEWR+WC2], edx
    movsxd rcx, dword ptr [r15+H_NEWL+DIR]
    mov edx, [r15+H_NEWL+VTOP]
    mov eax, [r15+H_NEWR+VTOP]
    add rdx, rcx
    sub rax, rcx
    vmovq xmm12, [r15+rdx+8]
    vmovhps xmm12, xmm12, [r15+rax+8]
    add rdx, rcx
    sub rax, rcx
    vmovq xmm13, [r15+rdx+8]
    vmovhps xmm13, xmm13, [r15+rax+8]
    vmovq xmm14, r8
    vpunpcklqdq xmm14, xmm14, xmm14
    vmovq xmm15, r9
    vpunpcklqdq xmm15, xmm15, xmm15
    call insert_pair
    vmovdqu ymm0, [r15+H_NEWL]
    vmovdqu ymm1, [r15+H_NEWR]
    vmovdqu [r15+rax+COLD], ymm0
    vmovdqu [r15+rax+COLD+32], ymm1
    mov eax, [r15+H_NEWL+WC]
    mov edx, [r15+H_NEWL+WC2]
    mov ecx, [r15+H_FILL]
    test ecx, ecx
    jz 11f
    cmp ecx, 1
    jne 10f
    mov ecx, eax
    neg ecx
    cmovns eax, ecx
10:
    cmp eax, 1
    jne 20f
11:
    xor eax, eax
    test edx, edx
    setg cl
    setnz al
    cmp dword ptr [r15+H_SYM], 0
    cmove eax, ecx
    and eax, 1
    mov ecx, [r15+H_OP]
    cmp ecx, 3
    je 15f
    cmp ecx, 2
    je 14f
    cmp ecx, 1
    jne 13f
    xor eax, [r15+H_TYPE]
13:
    xor eax, 1
14:
    test eax, eax
    jz 20f
15:
    mov ecx, 1
    call add_min
    cmp [r15+rdi*8+TYC], r9
    je 20f
    cmp [r15+rdi*8+CXC-8], r8
    jne 20f
    dec rdi
    xor edx, edx
    call try_join_left
    inc rdi
20:
    mov rbx, rdi
    inc rdi
21:
    lea rax, [rdi+1]
    cmp rax, r14
    jae 25f
    cmp r8, [r15+rdi*8+CXC+8]
    jl 25f
    jg 22f
    mov esi, edi
    shl rsi, 5
    lea rsi, [r15+rsi+COLD]
    inc rdi
    call order_tie
    lea rdi, [rdi-1]
    jz 25f
22:
    call cross
    inc rdi
    jmp 21b
25:
    mov r10, [r15+rdi*8+TYC]
    cmp r10, r9
    je 26f
    cmp rbp, r10
    cmovl rbp, r10
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 27f
    lea rax, [rdi+1]
    cmp rax, r14
    jae 27f
    cmp [r15+rdi*8+CXC+8], r8
    jne 27f
    mov esi, 1
    xor edx, edx
    call try_join
    jmp 27f
26:
    call push_horz
27:
    mov rdi, rbx
    mov r10, [r15+rdi*8+TYC]
    cmp r10, r9
    je 28f
    cmp rbp, r10
    cmovl rbp, r10
    jmp .Lim_next
28:
    call push_horz
    jmp .Lim_next
.Lim_done:
    cmp rbp, [r15+rcx+MY]
    cmovl rbp, [r15+rcx+MY]
    pop rax
    pop rbx
    ret
endfn insert_minima

fn trial
    mov ecx, [r15+H_SEGEND]
    mov [r15+rcx+SL], eax
    add ecx, 32
    mov [r15+H_SEGEND], ecx
    capacity ecx, SEGS+32*MAXK
    ret
endfn trial

fn top_x_at
    mov rax, r10
    sub rax, [r15+rsi*8+BYC]
    vxorpd xmm0, xmm0, xmm0
    vcvtsi2sd xmm0, xmm0, rax
    vmulsd xmm0, xmm0, [r15+rsi*8+DXC]
    vcvtsd2si rax, xmm0
    add rax, [r15+rsi*8+BXC]
    ret
endfn top_x_at

fn heading
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov rax, [r15+rax]
    mov rdx, [r15+rdi*8+CXC]
    cmp rax, [r15+rdi*8+BXC]
    je 3f
    cmp rdx, rax
    jge 2f
    mov [r15+H_HL], rdx
    mov [r15+H_HR], rax
    mov dword ptr [r15+H_LTR], 1
    ret
2:
    mov [r15+H_HL], rax
    mov [r15+H_HR], rdx
    mov dword ptr [r15+H_LTR], 0
    ret
3:
    mov [r15+H_HL], rdx
    mov [r15+H_HR], rdx
    mov dword ptr [r15+H_LTR], 0
    mov eax, [r15+H_VM]
    lea rdx, [rdi+1]
4:
    cmp rdx, r14
    jae 5f
    add rcx, 32
    cmp [r15+rcx+COLD+VTOP], eax
    je 6f
    inc rdx
    jmp 4b
6:
    mov dword ptr [r15+H_LTR], 1
5:
    ret
endfn heading

fn horizontal_run
    push rbx
    mov rbx, rdi
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VMAX]
    xor edx, edx
    cmp [r15+rax+8], r13
    cmovne eax, edx
    mov [r15+H_VM], eax
    call heading
    cmp dword ptr [r15+rbx*4+OREC], 0
    je .Lhr_outer
    mov rdi, rbx
    mov r8, [r15+rbx*8+CXC]
    mov r9, r13
    call add_op
    call trial
.Lhr_outer:
.Lhr_inner:
    mov rsi, rbx
    cmp dword ptr [r15+H_LTR], 0
    je 1f
    inc rsi
    cmp rsi, r14
    jae .Lhr_end
    jmp 2f
1:
    dec rsi
    js .Lhr_end
2:
    mov ecx, esi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r11d, [r15+H_VM]
    cmp eax, r11d
    je .Lhr_pair
    mov edx, ebx
    shl rdx, 5
    cmp r11d, [r15+rdx+COLD+VTOP]
    je .Lhr_cross
    mov rax, [r15+rsi*8+CXC]
    cmp dword ptr [r15+H_LTR], 0
    je 3f
    cmp rax, [r15+H_HR]
    jg .Lhr_end
    jmp 4f
3:
    cmp rax, [r15+H_HL]
    jl .Lhr_end
4:
    mov ecx, [r15+rdx+COLD+VTOP]
    cmp rax, [r15+rcx]
    jne .Lhr_cross
    mov r10, [r15+rsi*8+TYC]
    cmp r10, [r15+rsi*8+BYC]
    je .Lhr_cross
    movsxd rdx, dword ptr [r15+rdx+COLD+DIR]
    add rcx, rdx
    mov r10, [r15+rcx+8]
    call top_x_at
    cmp dword ptr [r15+H_LTR], 0
    je 5f
    cmp rax, [r15+rcx]
    jge .Lhr_end
    jmp .Lhr_cross
5:
    cmp rax, [r15+rcx]
    jle .Lhr_end
.Lhr_cross:
    mov r8, [r15+rsi*8+CXC]
    mov r9, r13
    mov [r15+H_T0], r8
    cmp dword ptr [r15+H_LTR], 0
    je 6f
    mov rdi, rbx
    call cross
    mov rdi, rbx
    test rdi, rdi
    jz 61f
    mov rax, [r15+rdi*8+CXC-8]
    cmp rax, [r15+rdi*8+CXC]
    jne 61f
    dec rdi
    xor edx, edx
    call try_join_left
61:
    inc rbx
    jmp 7f
6:
    mov rdi, rsi
    call cross
    lea rax, [rbx+1]
    cmp rax, r14
    jae 62f
    mov rax, [r15+rbx*8+CXC]
    cmp rax, [r15+rbx*8+CXC+8]
    jne 62f
    mov rdi, rbx
    mov esi, 1
    xor edx, edx
    call try_join
62:
    dec rbx
7:
    mov rax, [r15+H_T0]
    mov [r15+rbx*8+CXC], rax
    mov eax, [r15+rbx*4+OREC]
    test eax, eax
    jz .Lhr_inner
    mov ecx, eax
    and ecx, -2
    mov ecx, [r15+rcx+RPTS]
    test al, 1
    mov eax, [r15+rcx+ONEXT]
    cmovnz eax, ecx
    call trial
    jmp .Lhr_inner
.Lhr_pair:
    mov [r15+H_PAIR], rsi
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 12f
    test dword ptr [r15+rcx+COLD+META], M_JOIN
    jz 9f
    mov ecx, [r15+rcx+COLD+VTOP]
    mov r8, [r15+rcx]
    mov r9, [r15+rcx+8]
    mov rdi, rsi
    call split
9:
    mov ecx, ebx
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov rdi, rbx
    cmp eax, [r15+H_VM]
    je 11f
    call add_op
    call advance
    jmp 9b
11:
    mov rsi, [r15+H_PAIR]
    cmp rdi, rsi
    cmova rdi, rsi
    call add_max
12:
    mov rdi, rbx
    mov rsi, [r15+H_PAIR]
    cmp rdi, rsi
    cmova rdi, rsi
    call erase2
    pop rbx
    ret
.Lhr_end:
    mov rdi, rbx
    mov ecx, ebx
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    movsxd rdx, dword ptr [r15+rcx+COLD+DIR]
    add rdx, rax
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    cmp [r15+rdx+8], r13
    jne 15f
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 13f
    call add_op
13:
    call advance
    mov rdi, rbx
    call heading
    jmp .Lhr_outer
15:
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 16f
    call add_op
    call trial
16:
    mov rdi, rbx
    call advance
    pop rbx
    ret
endfn horizontal_run

fn horizontals
    mov ecx, [r15+H_STACKN]
    test ecx, ecx
    jz 9f
    dec ecx
    mov [r15+H_STACKN], ecx
    mov eax, [r15+rcx*4+STACK]
    lea rcx, [r15+COLD+EID]
    xor edi, edi
1:
    cmp rdi, r14
    jae horizontals
    cmp [rcx], eax
    je 2f
    add rcx, 32
    inc rdi
    jmp 1b
2:
    call horizontal_run
    jmp horizontals
9:
    ret
endfn horizontals

fn real_rec
1:
    test ecx, ecx
    jz 2f
    cmp dword ptr [r15+rcx+RPTS], 0
    jne 2f
    mov ecx, [r15+rcx+ROWN]
    jmp 1b
2:
    ret
endfn real_rec

fn dup_after
    mov ecx, [r15+rax+ONEXT]
    mov edx, eax
    jmp dup_link
endfn dup_after

fn dup_before
    mov ecx, eax
    mov edx, [r15+rax+OPREV]
endfn dup_before
fn dup_link
    vmovdqu xmm0, [r15+rax]
    mov eax, [r15+rax+OREC_]
    vmovdqu [r15+r12], xmm0
    mov [r15+r12+OREC_], eax
    mov dword ptr [r15+r12+OHORZ], 0
    mov [r15+r12+ONEXT], ecx
    mov [r15+r12+OPREV], edx
    mov [r15+rcx+OPREV], r12d
    mov [r15+rdx+ONEXT], r12d
    mov eax, r12d
    add r12d, 32
    capacity r12d, OPS+32*MAXN
    ret
endfn dup_link

fn push_join
    mov ecx, [r15+H_JOINEND]
    mov [r15+rcx], r10d
    mov [r15+rcx+4], r11d
    add ecx, 8
    mov [r15+H_JOINEND], ecx
    capacity ecx, JOINS+8*MAXM
    ret
endfn push_join

fn convert_segments
    push rbx
    push rbp
    push rax
    lea rbx, [r15+SEGS]
    mov rbp, rbx
1:
    mov eax, [r15+H_SEGEND]
    add rax, r15
    cmp rbx, rax
    jae .Lcs_sort
    mov eax, [rbx+SL]
    mov ecx, [r15+rax+OREC_]
    call real_rec
    mov r9, [r15+rax+OY]
    mov esi, eax
    mov edi, eax
    cmp dword ptr [r15+rcx+RACT], 0
    je 4f
    mov r10d, [r15+rcx+RPTS]
    mov r11d, [r15+r10+ONEXT]
2:
    cmp esi, r11d
    je 3f
    mov edx, [r15+rsi+OPREV]
    cmp [r15+rdx+OY], r9
    jne 3f
    mov esi, edx
    jmp 2b
3:
    cmp edi, r10d
    je 6f
    mov edx, [r15+rdi+ONEXT]
    cmp [r15+rdx+OY], r9
    jne 6f
    mov edi, edx
    jmp 3b
4:
    mov edx, [r15+rsi+OPREV]
    cmp edx, edi
    je 5f
    cmp [r15+rdx+OY], r9
    jne 5f
    mov esi, edx
    jmp 4b
5:
    mov edx, [r15+rdi+ONEXT]
    cmp edx, esi
    je 6f
    cmp [r15+rdx+OY], r9
    jne 6f
    mov edi, edx
    jmp 5b
6:
    mov rax, [r15+rsi+OX]
    xor ecx, ecx
    cmp rax, [r15+rdi+OX]
    je 8f
    setl cl
    jl 7f
    xchg esi, edi
7:
    cmp dword ptr [r15+rsi+OHORZ], 0
    jne 8f
    mov dword ptr [r15+rsi+OHORZ], 1
    mov rax, [r15+rsi+OX]
    mov qword ptr [rbp], 0
    mov [rbp+SKEY], rax
    mov [rbp+SL], esi
    mov [rbp+SR], edi
    mov [rbp+SLTR], ecx
    add rbp, 32
8:
    add rbx, 32
    jmp 1b
.Lcs_sort:
    mov dword ptr [r15+H_SEGEND], SEGS
    lea rsi, [r15+SEGS]
    lea rax, [rsi+32]
    cmp rbp, rax
    jbe .Lcs_done
    mov rdi, rbp
    lea rdx, [r15+SEGT]
    call stable32
    lea rbx, [r15+SEGS]
    mov dword ptr [r15+H_MOVED], 0
.Lcs_i:
    lea rdi, [rbx+32]
    cmp rdi, rbp
    jae .Lcs_done
    mov eax, [rbx+SR]
    mov r8, [r15+rax+OX]
.Lcs_j:
    cmp [rdi+SKEY], r8
    jl 1f
    cmp dword ptr [r15+H_MOVED], 0
    je .Lcs_inext
1:
    mov eax, [rdi+SL]
    cmp [r15+rax+OX], r8
    jge .Lcs_jnext
    mov ecx, [rbx+SLTR]
    cmp ecx, [rdi+SLTR]
    je .Lcs_jnext
    mov edx, [rdi+SR]
    mov rsi, [r15+rdx+OX]
    mov edx, [rbx+SL]
    cmp rsi, [r15+rdx+OX]
    jle .Lcs_jnext
    mov r9, [r15+rdx+OY]
    test ecx, ecx
    jz 5f
1:
    mov ecx, [r15+rdx+ONEXT]
    cmp [r15+rcx+OY], r9
    jne 2f
    mov rsi, [r15+rcx+OX]
    cmp rsi, [r15+rax+OX]
    jg 2f
    mov edx, ecx
    jmp 1b
2:
    mov ecx, [r15+rax+OPREV]
    cmp [r15+rcx+OY], r9
    jne 3f
    mov rsi, [r15+rcx+OX]
    cmp rsi, [r15+rdx+OX]
    jg 3f
    mov eax, ecx
    jmp 2b
3:
    mov [rbx+SL], edx
    mov [rdi+SL], eax
    mov esi, eax
    mov eax, edx
    call dup_after
    mov r10d, eax
    mov eax, esi
    call dup_before
    mov r11d, eax
    call push_join
    jmp .Lcs_moved
5:
    mov ecx, [r15+rdx+OPREV]
    cmp [r15+rcx+OY], r9
    jne 6f
    mov rsi, [r15+rcx+OX]
    cmp rsi, [r15+rax+OX]
    jg 6f
    mov edx, ecx
    jmp 5b
6:
    mov ecx, [r15+rax+ONEXT]
    cmp [r15+rcx+OY], r9
    jne 7f
    mov rsi, [r15+rcx+OX]
    cmp rsi, [r15+rdx+OX]
    jg 7f
    mov eax, ecx
    jmp 6b
7:
    mov [rbx+SL], edx
    mov [rdi+SL], eax
    mov esi, edx
    call dup_after
    mov r10d, eax
    mov eax, esi
    call dup_before
    mov r11d, eax
    call push_join
.Lcs_moved:
    mov eax, [rbx+SL]
    mov rax, [r15+rax+OX]
    cmp rax, [rbx+SKEY]
    setl cl
    mov eax, [rdi+SL]
    mov rax, [r15+rax+OX]
    cmp rax, [rdi+SKEY]
    setl dl
    or cl, dl
    or [r15+H_MOVED], cl
.Lcs_jnext:
    add rdi, 32
    cmp rdi, rbp
    jb .Lcs_j
.Lcs_inext:
    add rbx, 32
    jmp .Lcs_i
.Lcs_done:
    pop rax
    pop rbp
    pop rbx
    ret
endfn convert_segments

fn closest
    vmovdqu xmm4, [r15+rcx]
    vmovq xmm5, [r15+rax*8+BXC]
    vmovhps xmm5, xmm5, [r15+rax*8+BYC]
    vpsubq xmm4, xmm4, xmm5
    vcvtqq2pd xmm4, xmm4
    vpsubq xmm6, xmm3, xmm5
    vcvtqq2pd xmm6, xmm6
    vmulpd xmm6, xmm6, xmm4
    vhaddpd xmm6, xmm6, xmm6
    vmulpd xmm7, xmm4, xmm4
    vhaddpd xmm7, xmm7, xmm7
    vdivsd xmm6, xmm6, xmm7
    vxorpd xmm7, xmm7, xmm7
    vmaxsd xmm6, xmm6, xmm7
    vminsd xmm6, xmm6, [rip+c_one]
    vmovddup xmm6, xmm6
    vmulpd xmm6, xmm6, xmm4
    vcvtpd2qq xmm6, xmm6
    vpaddq xmm3, xmm6, xmm5
    ret
endfn closest

fn node_point
    mov ecx, edi
    shl rcx, 5
    mov edx, esi
    shl rdx, 5
    mov ecx, [r15+rcx+COLD+VTOP]
    mov edx, [r15+rdx+COLD+VTOP]
    vmovq xmm0, [r15+rdi*8+BXC]
    vmovhps xmm0, xmm0, [r15+rdi*8+BYC]
    vmovq xmm1, [r15+rsi*8+BXC]
    vmovhps xmm1, xmm1, [r15+rsi*8+BYC]
    vmovdqu xmm2, [r15+rcx]
    vmovdqu xmm3, [r15+rdx]
    vpsubq xmm4, xmm2, xmm0
    vpsubq xmm5, xmm3, xmm1
    vpsubq xmm6, xmm0, xmm1
    vcvtqq2pd xmm4, xmm4
    vcvtqq2pd xmm5, xmm5
    vcvtqq2pd xmm6, xmm6
    vpermilpd xmm7, xmm4, 1
    vmulpd xmm7, xmm7, xmm5
    vhsubpd xmm7, xmm7, xmm7
    vpermilpd xmm8, xmm5, 1
    vmulpd xmm8, xmm8, xmm6
    vhsubpd xmm8, xmm8, xmm8
    vxorpd xmm9, xmm9, xmm9
    vucomisd xmm7, xmm9
    je 3f
    vdivsd xmm8, xmm8, xmm7
    vmovdqa xmm3, xmm0
    vucomisd xmm9, xmm8
    jae 4f
    vmovdqa xmm3, xmm2
    vucomisd xmm8, [rip+c_one]
    jae 4f
    vmovddup xmm8, xmm8
    vmulpd xmm8, xmm8, xmm4
    vcvtqq2pd xmm3, xmm0
    vaddpd xmm3, xmm3, xmm8
    vcvttpd2qq xmm3, xmm3
    jmp 4f
3:
    vmovq xmm3, [r15+rdi*8+CXC]
    vpinsrq xmm3, xmm3, r13, 1
4:
    vpextrq r9, xmm3, 1
    cmp r9, [r15+H_BOTY]
    jg 5f
    cmp r9, r13
    jl 5f
    vmovq r8, xmm3
45:
    ret
5:
    vmovddup xmm9, [rip+c_absmask]
    vandpd xmm7, xmm9, [r15+rdi*8+DXC]
    vandpd xmm8, xmm9, [r15+rsi*8+DXC]
    vmovsd xmm9, [rip+c_hundred]
    vucomisd xmm7, xmm9
    jbe 6f
    vucomisd xmm8, xmm9
    jbe 51f
    vucomisd xmm7, xmm8
    jbe 52f
51:
    mov rax, rdi
    call closest
    vpextrq r9, xmm3, 1
    vmovq r8, xmm3
    jmp 45b
52:
    mov rax, rsi
    mov ecx, edx
    call closest
    vpextrq r9, xmm3, 1
    vmovq r8, xmm3
    jmp 45b
6:
    vucomisd xmm8, xmm9
    ja 52b
    mov r10, [r15+H_BOTY]
    cmp r9, r13
    cmovl r10, r13
    mov r9, r10
    mov [r15+H_T1], rsi
    vucomisd xmm8, xmm7
    cmova rsi, rdi
    call top_x_at
    mov r8, rax
    mov rsi, [r15+H_T1]
    jmp 45b
endfn node_point

fn add_node
    call node_point
    mov eax, [r15+H_NODEEND]
    mov [r15+rax], r9
    mov [r15+rax+8], r8
    mov [r15+rax+NA], edi
    mov [r15+rax+NB], esi
    add eax, 32
    mov [r15+H_NODEEND], eax
    capacity eax, NODES+32*MAXM
    ret
endfn add_node

fn build_nodes
    push rbx
    mov dword ptr [r15+H_NODEEND], NODES
4:
    mov rax, [r15+r8*8+CXC]
    mov rdx, [r15+r8*8+CXC-8]
    mov rcx, r8
5:
    cmp rcx, r9
    jae 6f
    mov r10, [r15+rcx*8+CXC]
    cmp rdx, r10
    cmovl rdx, r10
    inc rcx
    mov r10, [r15+rcx*8+CXC]
    cmp rax, r10
    cmovg rax, r10
    jmp 5b
6:
    dec r8
7:
    test r8, r8
    jz 8f
    cmp [r15+r8*8+CXC-8], rax
    jle 8f
    dec r8
    jmp 7b
8:
    lea rcx, [r9+1]
    cmp rcx, r14
    jae 9f
    cmp [r15+rcx*8+CXC], rdx
    jge 9f
    mov r9, rcx
    jmp 8b
9:
    mov rax, r9
    sub rax, r8
    cmp rax, 8
    jb .Lix_few
.Lix_merge:
    mov rax, r8
10:
    mov [r15+rax*4+ORD], eax
    mov [r15+rax*4+WHERE], eax
    inc rax
    cmp rax, r9
    jbe 10b
    mov [r15+H_LO], r8
    inc r9
    mov [r15+H_HI], r9
    lea rax, [r8+2]
    cmp rax, r9
    jne 11f
    mov rdi, r8
    lea rsi, [r8+1]
    call add_node
    jmp .Lix_sort
11:
    mov ebx, 1
.Lix_level:
    lea rax, [rbx+rbx-1]
    not rax
    and rax, [r15+H_LO]
    mov rcx, rax
    lea r8, [rcx+rbx]
    cmp rbx, [r15+H_HI]
    jae .Lix_sort
.Lix_pair:
    lea r8, [rcx+rbx]
    cmp r8, [r15+H_HI]
    jae .Lix_next
    cmp r8, [r15+H_LO]
    jbe .Lix_skip
    lea r9, [r8+rbx]
    cmp r9, [r15+H_HI]
    cmova r9, [r15+H_HI]
    mov eax, [r15+r8*4+ORD-4]
    mov edx, [r15+r8*4+ORD]
    mov rax, [r15+rax*8+CXC]
    cmp rax, [r15+rdx*8+CXC]
    jle .Lix_skip
    mov r10, rcx
    cmp r10, [r15+H_LO]
    cmovb r10, [r15+H_LO]
    mov [r15+H_FROM], r10
    mov r11, r8
    mov rdi, r10
2:
    cmp r10, r8
    jae 6f
    cmp r11, r9
    jae 5f
    mov eax, [r15+r10*4+ORD]
    mov edx, [r15+r11*4+ORD]
    mov rsi, [r15+rdx*8+CXC]
    cmp rsi, [r15+rax*8+CXC]
    jl 3f
    mov [r15+rdi*4+TMPO], eax
    inc r10
    inc rdi
    jmp 2b
3:
    mov [r15+rdi*4+TMPO], edx
    inc rdi
    push rcx
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r8
    push rdx
4:
    mov rax, [rsp+8]
    dec rax
    mov [rsp+8], rax
    mov edi, [r15+rax*4+ORD]
    mov esi, [rsp]
    call add_node
    mov rax, [rsp+8]
    cmp rax, [rsp+24]
    ja 4b
    pop rdx
    pop r8
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rcx
    inc r11
    jmp 2b
5:
    mov eax, [r15+r10*4+ORD]
    mov [r15+rdi*4+TMPO], eax
    inc r10
    inc rdi
    cmp r10, r8
    jb 5b
6:
    mov rsi, [r15+H_FROM]
7:
    mov eax, [r15+rsi*4+TMPO]
    mov [r15+rsi*4+ORD], eax
    inc rsi
    cmp rsi, rdi
    jb 7b
.Lix_skip:
    lea rcx, [rcx+rbx*2]
    jmp .Lix_pair
.Lix_next:
    add rbx, rbx
    jmp .Lix_level
.Lix_few:
    push rbp
    push r12
    push r14
    mov [r15+H_LO], r8
    mov [r15+H_HI], r9
    mov r12, r8
    mov r14, rax
    mov rcx, r8
    and rcx, -8
    mov edx, r8d
    and edx, 7
    vpbroadcastq zmm30, rdx
    vpaddq zmm30, zmm30, [rip+c_count]
    vmovdqa64 zmm29, [r15+rcx*8+CXC]
    vpermt2q zmm29, zmm30, [r15+rcx*8+CXC+64]
    vpbroadcastd ymm30, r8d
    vpaddd ymm30, ymm30, [rip+c_count4]
    vmovdqu32 [r15+r8*4+WHERE], ymm30
    mov ebp, 1
.Lif_right:
    lea rsi, [r12+rbp]
    vpcmpgtq k1, zmm29, qword ptr [r15+rsi*8+CXC]{1to8}
    kmovb ebx, k1
    bzhi ebx, ebx, ebp
    test ebx, ebx
    jz .Lif_next
.Lif_left:
    lzcnt edi, ebx
    xor edi, 31
    btr ebx, edi
    add rdi, r12
    lea rsi, [r12+rbp]
    call node_point
    mov eax, [r15+H_NODEEND]
    mov [r15+rax], r9
    mov [r15+rax+8], r8
    mov [r15+rax+NA], edi
    mov [r15+rax+NB], esi
    add eax, 32
    mov [r15+H_NODEEND], eax
    test ebx, ebx
    jnz .Lif_left
.Lif_next:
    inc ebp
    cmp ebp, r14d
    jbe .Lif_right
    pop r14
    pop r12
    pop rbp
    lea rsi, [r15+NODES]
    mov edi, [r15+H_NODEEND]
    add rdi, r15
    call insertion32
    lea rcx, [r15+NODES+32]
1:
    cmp rcx, rdi
    jae 2f
    mov rax, [rcx]
    mov rdx, [rcx+8]
    xor rax, [rcx-32]
    xor rdx, [rcx-24]
    add rcx, 32
    or rax, rdx
    jnz 1b
    mov dword ptr [r15+H_NODEEND], NODES
    mov r8, [r15+H_LO]
    mov r9, [r15+H_HI]
    jmp .Lix_merge
2:
    pop rbx
    ret
.Lix_sort:
    pop rbx
    mov eax, [r15+H_NODEEND]
    cmp eax, NODES+32
    ja sort_nodes
    ret
endfn build_nodes

.macro next_node
    mov ecx, [rbx+NA]
    mov edx, [rbx+NB]
    mov edi, [r15+rcx*4+WHERE]
    mov esi, [r15+rdx*4+WHERE]
    sub esi, edi
    cmp esi, 1
    je 774f
    cmp esi, -1
    je 774f
    mov r8, rbx
772:
    add r8, 32
    mov ecx, [r8+NA]
    mov edx, [r8+NB]
    mov edi, [r15+rcx*4+WHERE]
    mov esi, [r15+rdx*4+WHERE]
    sub esi, edi
    cmp esi, 1
    je 773f
    cmp esi, -1
    jne 772b
773:
    swap32 rbx, r8
774:
    mov [r15+rdx*4+WHERE], edi
    lea eax, [rdi+1]
    mov [r15+rcx*4+WHERE], eax
    mov r9, [rbx]
    mov r8, [rbx+8]
.endm

fn intersect
    push rbx
    push rax
    call build_nodes
    lea rbx, [r15+NODES]
.Lix_node:
    mov eax, [r15+H_NODEEND]
    add rax, r15
    cmp rbx, rax
    jae .Lix_done
    next_node
    call cross
    joins_after_cross
    add rbx, 32
    jmp .Lix_node
.Lix_done:
    pop rax
    pop rbx
    ret
endfn intersect

fn tops_from
    push rbx
    push rax
    mov rbx, rdi
.Ltp_next:
    vpbroadcastq zmm16, r13
    mov rax, rbx
    and rax, -8
    mov ecx, ebx
    and ecx, 7
    mov edx, 255
    shl edx, cl
    and edx, 255
1:
    cmp rax, r14
    jae .Ltp_done
    vpcmpeqq k1, zmm16, [r15+rax*8+TYC]
    kmovb ecx, k1
    and ecx, edx
    jnz 2f
    mov edx, 255
    add rax, 8
    jmp 1b
2:
    tzcnt ecx, ecx
    lea rbx, [rax+rcx]
    cmp rbx, r14
    jae .Ltp_done
    mov ecx, ebx
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov [r15+rbx*8+CXC], r8
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Ltp_max
    mov rdi, rbx
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 3f
    call add_op
3:
    call advance
    mov rdi, rbx
    inc rbx
    cmp [r15+rdi*8+TYC], r13
    jne .Ltp_next
    call push_horz
    jmp .Ltp_next
.Ltp_max:
    lea rsi, [rbx+1]
4:
    cmp rsi, r14
    jae 5f
    add rcx, 32
    cmp [r15+rcx+COLD+VTOP], eax
    je 6f
    inc rsi
    jmp 4b
5:
    inc rbx
    jmp .Ltp_next
6:
    mov [r15+H_PAIR], rsi
    test dword ptr [r15+rcx+COLD+META], M_JOIN
    setnz al
    mov [r15+H_T2], al
    mov rdi, rbx
    mov ecx, ebx
    shl rcx, 5
    test dword ptr [r15+rcx+COLD+META], M_JOIN
    jz 7f
    call split
7:
    cmp byte ptr [r15+H_T2], 0
    je 8f
    mov rdi, [r15+H_PAIR]
    mov ecx, edi
    shl rcx, 5
    test dword ptr [r15+rcx+COLD+META], M_JOIN
    jz 8f
    call split
8:
    mov rdi, rbx
9:
    lea rax, [rdi+1]
    cmp rax, [r15+H_PAIR]
    jae 10f
    call cross
    inc rdi
    jmp 9b
10:
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 11f
    call add_max
11:
    call erase2
    jmp .Ltp_next
.Ltp_done:
    pop rax
    pop rbx
    ret
endfn tops_from


.macro append_op slow
    mov r11d, esi
    and r11d, -2
    mov eax, [r15+r11+RPTS]
    mov ecx, [r15+rax+ONEXT]
    test sil, 1
    mov r10d, ecx
    cmovnz r10d, eax
    cmp [r15+r10+OX], r8
    je 772f
771:
    mov [r15+r12+OX], r8
    mov [r15+r12+OY], r13
    mov [r15+r12+ONEXT], ecx
    mov [r15+r12+OPREV], eax
    mov [r15+r12+OREC_], r11d
    mov dword ptr [r15+r12+OHORZ], 0
    mov [r15+rcx+OPREV], r12d
    mov [r15+rax+ONEXT], r12d
    test sil, 1
    cmovnz eax, r12d
    mov [r15+r11+RPTS], eax
    add r12d, 32
    capacity r12d, OPS+32*MAXN
    jmp 773f
772:
    cmp [r15+r10+OY], r13
    jne 771b
773:
.endm


.macro top_max_8 src
    vextracti64x4 ymm18, zmm\src, 1
    vpmaxsq ymm18, ymm18, ymm\src
    vextracti32x4 xmm17, ymm18, 1
    vpmaxsq xmm17, xmm17, xmm18
    vpunpckhqdq xmm18, xmm17, xmm17
    vpmaxsq xmm19, xmm17, xmm18
.endm
.macro top_max_4 src
    vextracti32x4 xmm17, ymm\src, 1
    vpmaxsq xmm17, xmm17, xmm\src
    vpunpckhqdq xmm18, xmm17, xmm17
    vpmaxsq xmm19, xmm17, xmm18
.endm
fn flush_8
    kmovb k6, ebx
    vmovdqa64 zmm0, zmm22
    vmovdqa64 zmm1, zmm27
    vmovdqa64 zmm2, zmm28
    vmovdqa64 zmm2{k6}, zmm27
    vmovdqa64 zmm1{k6}, zmm22
    vmovdqa64 zmm0{k6}, zmm16
    vmovdqa64 [r15+BXC], zmm20
    vmovdqa64 [r15+BYC], zmm21
    vmovdqa64 [r15+TYC], zmm0
    vmovdqa64 [r15+DXC], zmm23
    vmovdqa64 [r15+N1C], zmm1
    vmovdqa64 [r15+N2C], zmm2
    ret
endfn flush_8

fn flush_4
    kmovb k6, ebx
    vmovdqa64 ymm0, ymm22
    vmovdqa64 ymm1, ymm27
    vmovdqa64 ymm2, ymm28
    vmovdqa64 ymm2{k6}, ymm27
    vmovdqa64 ymm1{k6}, ymm22
    vmovdqa64 ymm0{k6}, ymm16
    vmovdqa64 [r15+BXC], ymm20
    vmovdqa64 [r15+BYC], ymm21
    vmovdqa64 [r15+TYC], ymm0
    vmovdqa64 [r15+DXC], ymm23
    vmovdqa64 [r15+N1C], ymm1
    vmovdqa64 [r15+N2C], ymm2
    vinserti64x4 zmm0, zmm25, ymm0, 0
    ret
endfn flush_4

fn lowest_top
    vpbroadcastq zmm16, r13
    vpcmpgtq k3, zmm16, zmm0
    vmovdqa64 zmm1, zmm25
    vmovdqa64 zmm1{k3}, zmm0
    vextracti64x4 ymm2, zmm1, 1
    vpmaxsq ymm1, ymm1, ymm2
    vextracti128 xmm2, ymm1, 1
    vpmaxsq xmm1, xmm1, xmm2
    vpunpckhqdq xmm2, xmm1, xmm1
    vpmaxsq xmm1, xmm1, xmm2
    vmovq rbp, xmm1
    ret
endfn lowest_top

.macro neighbour_bounds
    vmovq xmm4, [r15+rdi*8+BXC-8]
    vmovhps xmm4, xmm4, [r15+rdi*8+BXC+8]
    vmovq xmm5, [r15+rdi*8+BYC-8]
    vmovhps xmm5, xmm5, [r15+rdi*8+BYC+8]
    vmovq xmm6, [r15+rdi*8+DXC-8]
    vmovhps xmm6, xmm6, [r15+rdi*8+DXC+8]
    vpsubq xmm5, xmm16, xmm5
    vcvtqq2pd xmm4, xmm4
    vcvtqq2pd xmm5, xmm5
    vmulpd xmm5, xmm5, xmm6
    vaddpd xmm4, xmm4, xmm5
    vcvtsi2sd xmm7, xmm15, r8
    vmovddup xmm7, xmm7
    vmovddup xmm8, [r15+rdi*8+DXC]
    vsubpd xmm4, xmm4, xmm7
    vsubpd xmm6, xmm6, xmm8
    vxorpd xmm4, xmm4, [rip+c_signbit16]
    vxorpd xmm6, xmm6, [rip+c_signbit16]
    vmovddup xmm8, [rip+c_rate]
    vmovddup xmm9, [rip+c_gap]
    vmaxpd xmm6, xmm6, xmm8
    vsubpd xmm4, xmm4, xmm9
    vmovmskpd eax, xmm4
    vdivpd xmm4, xmm4, xmm6
    vpermilpd xmm5, xmm4, 1
    vminsd xmm4, xmm4, xmm5
    vcvtsi2sd xmm5, xmm15, r13
    vsubsd xmm5, xmm5, xmm4
    vaddsd xmm5, xmm5, [rip+c_one]
    vmaxsd xmm20, xmm20, xmm5
.endm

fn pair_bound
    vmovdqu xmm4, [r15+rdi*8+BXC-8]
    vpsubq xmm5, xmm16, [r15+rdi*8+BYC-8]
    vmovupd xmm6, [r15+rdi*8+DXC-8]
    vcvtqq2pd xmm4, xmm4
    vcvtqq2pd xmm5, xmm5
    vmulpd xmm5, xmm5, xmm6
    vaddpd xmm4, xmm4, xmm5
    vpermilpd xmm5, xmm4, 1
    vpermilpd xmm7, xmm6, 1
    vsubsd xmm4, xmm5, xmm4
    vsubsd xmm6, xmm7, xmm6
    vmaxsd xmm6, xmm6, [rip+c_rate]
    vsubsd xmm4, xmm4, [rip+c_gap]
    vdivsd xmm4, xmm4, xmm6
    vcvtsi2sd xmm5, xmm15, r13
    vsubsd xmm5, xmm5, xmm4
    vaddsd xmm5, xmm5, [rip+c_one]
    vmaxsd xmm20, xmm20, xmm5
    ret
endfn pair_bound

fn wide_bounds
    vbroadcastsd zmm4, [rip+c_far]
    vpxorq zmm5, zmm5, zmm5
    vbroadcastsd zmm6, [rip+c_gapint]
    vbroadcastsd zmm7, [rip+c_rate]
    vbroadcastsd zmm8, [rip+c_edge]
    vmovapd zmm9, zmm8
    xor ecx, ecx
.p2align 5
1:
    vcvtqq2pd zmm0, [r15+rcx*8+CXC]
    vmovapd zmm1, [r15+rcx*8+DXC]
    valignq zmm2, zmm0, zmm4, 7
    valignq zmm3, zmm1, zmm5, 7
    vmovapd zmm4, zmm0
    vmovapd zmm5, zmm1
    vcmppd k1, zmm2, zmm8, 1
    vsubpd zmm0, zmm0, zmm2
    vsubpd zmm1, zmm1, zmm3
    vsubpd zmm0, zmm0, zmm6
    vmaxpd zmm1, zmm1, zmm7
    vdivpd zmm0, zmm0, zmm1
    vminpd zmm9{k1}, zmm9, zmm0
    add rcx, 8
    cmp rcx, r14
    jb 1b
    vextractf64x4 ymm0, zmm9, 1
    vminpd ymm0, ymm0, ymm9
    vextractf128 xmm1, ymm0, 1
    vminpd xmm0, xmm0, xmm1
    vpermilpd xmm1, xmm0, 1
    vminsd xmm0, xmm0, xmm1
    vcvtsi2sd xmm20, xmm15, r13
    vsubsd xmm20, xmm20, xmm0
    vaddsd xmm20, xmm20, [rip+c_one]
    ret
endfn wide_bounds

fn fill_x
    vpbroadcastq zmm1, r13
    xor ecx, ecx
1:
    vpsubq zmm0, zmm1, [r15+rcx*8+BYC]
    vcvtqq2pd zmm0, zmm0
    vmulpd zmm0, zmm0, [r15+rcx*8+DXC]
    vcvtpd2qq zmm0, zmm0
    vpaddq zmm0, zmm0, [r15+rcx*8+BXC]
    vmovdqa64 [r15+rcx*8+CXC], zmm0
    add rcx, 8
    cmp rcx, r14
    jbe 1b
    ret
endfn fill_x

fn grow_tops
    add ecx, 64
    mov [r15+H_HW], ecx
    lea eax, [r14+7]
    and eax, -8
1:
    vmovdqa64 [r15+rax*8+TYC], zmm25
    add eax, 8
    cmp eax, ecx
    jb 1b
    ret
endfn grow_tops

.macro beam_positions
    vpbroadcastq zmm16, r13
    lea ecx, [r14+63]
    and ecx, -64
    cmp ecx, [r15+H_HW]
    jbe 771f
    call grow_tops
771:
    vmovdqa64 zmm17, zmm25
    vpsubq zmm18, zmm25, zmm16
    kxorb k4, k4, k4
    xor ecx, ecx
    lea r8, [r15+H_SPOT]
772:
    xor eax, eax
    lea r10, [rcx+64]
    cmp r10, r14
    cmova r10, r14
.p2align 5
773:
    vmovdqa64 zmm4, [r15+rcx*8+TYC]
    vpsubq zmm0, zmm16, [r15+rcx*8+BYC]
    vpsubq zmm4, zmm4, zmm16
    vcvtqq2pd zmm0, zmm0
    vpmaxuq zmm18, zmm18, zmm4
    vmulpd zmm0, zmm0, [r15+rcx*8+DXC]
    vptestnmq k2, zmm4, zmm4
    vcvtpd2qq zmm0, zmm0
    vpaddq zmm0, zmm0, [r15+rcx*8+BXC]
    kmovb edx, k2
    vmovdqa64 [r15+rcx*8+CXC], zmm0
    valignq zmm1, zmm0, zmm17, 7
    vmovdqa64 zmm17, zmm0
    vpcmpgtq k1, zmm1, zmm0
    korb k4, k4, k1
    shlx rdx, rdx, rcx
    or rax, rdx
    add rcx, 8
    cmp rcx, r10
    jb 773b
    mov [r8], rax
    add r8, 8
    cmp rcx, r14
    jb 772b
    vextracti64x4 ymm1, zmm18, 1
    vpmaxuq ymm1, ymm1, ymm18
    vextracti128 xmm2, ymm1, 1
    vpmaxuq xmm1, xmm1, xmm2
    vpunpckhqdq xmm2, xmm1, xmm1
    vpmaxuq xmm1, xmm1, xmm2
    vmovq rbp, xmm1
    add rbp, r13
    xor ecx, ecx
    mov [r15+H_GROUP], rcx
    mov [r15+H_SHIFT], rcx
    lea rcx, [r14+63]
    shr rcx, 6
    mov [r15+H_GROUPS], rcx
    mov rbx, [r15+H_SPOT]
.endm

.macro beam_tops
    vpbroadcastq zmm16, r13
    vpsubq zmm18, zmm25, zmm16
    lea r8, [r15+H_SPOT]
    xor ecx, ecx
.p2align 5
773:
    vmovdqa64 zmm0, [r15+rcx*8+TYC]
    vmovdqa64 zmm1, [r15+rcx*8+TYC+64]
    vmovdqa64 zmm2, [r15+rcx*8+TYC+128]
    vmovdqa64 zmm3, [r15+rcx*8+TYC+192]
    vmovdqa64 zmm4, [r15+rcx*8+TYC+256]
    vmovdqa64 zmm5, [r15+rcx*8+TYC+320]
    vmovdqa64 zmm6, [r15+rcx*8+TYC+384]
    vmovdqa64 zmm7, [r15+rcx*8+TYC+448]
    vpsubq zmm0, zmm0, zmm16
    vpsubq zmm1, zmm1, zmm16
    vpsubq zmm2, zmm2, zmm16
    vpsubq zmm3, zmm3, zmm16
    vpsubq zmm4, zmm4, zmm16
    vpsubq zmm5, zmm5, zmm16
    vpsubq zmm6, zmm6, zmm16
    vpsubq zmm7, zmm7, zmm16
    vptestnmq k0, zmm0, zmm0
    vptestnmq k1, zmm1, zmm1
    vptestnmq k2, zmm2, zmm2
    vptestnmq k3, zmm3, zmm3
    vptestnmq k4, zmm4, zmm4
    vptestnmq k5, zmm5, zmm5
    vptestnmq k6, zmm6, zmm6
    vptestnmq k7, zmm7, zmm7
    vpmaxuq zmm0, zmm0, zmm1
    vpmaxuq zmm2, zmm2, zmm3
    vpmaxuq zmm4, zmm4, zmm5
    vpmaxuq zmm6, zmm6, zmm7
    kunpckbw k0, k1, k0
    kunpckbw k2, k3, k2
    kunpckbw k4, k5, k4
    kunpckbw k6, k7, k6
    vpmaxuq zmm0, zmm0, zmm2
    vpmaxuq zmm4, zmm4, zmm6
    kunpckwd k0, k2, k0
    kunpckwd k4, k6, k4
    vpmaxuq zmm0, zmm0, zmm4
    kunpckdq k0, k4, k0
    vpmaxuq zmm18, zmm18, zmm0
    kmovq [r8], k0
    add r8, 8
    add rcx, 64
    cmp rcx, r14
    jb 773b
    vextracti64x4 ymm1, zmm18, 1
    vpmaxuq ymm1, ymm1, ymm18
    vextracti128 xmm2, ymm1, 1
    vpmaxuq xmm1, xmm1, xmm2
    vpunpckhqdq xmm2, xmm1, xmm1
    vpmaxuq xmm1, xmm1, xmm2
    vmovq rbp, xmm1
    add rbp, r13
    xor ecx, ecx
    mov [r15+H_GROUP], rcx
    mov [r15+H_SHIFT], rcx
    lea rcx, [r14+63]
    shr rcx, 6
    mov [r15+H_GROUPS], rcx
    mov rbx, [r15+H_SPOT]
.endm

.macro begin_sweep
    lea rsi, [r15+MINS]
    mov edi, [r15+H_NMIN]
    add rdi, r15
    lea rdx, [r15+MINT]
    call stable32
    mov eax, [r15+H_NMIN]
    mov rcx, 0x8000000000000000
    mov [r15+rax+MY], rcx
    xor r14d, r14d
    mov r12d, OPS+32
    mov r13, [r15+MINS+MY]
    mov rbp, rcx
    vpbroadcastq zmm25, rcx
    not rcx
    vpbroadcastq zmm24, rcx
    vpxorq zmm26, zmm26, zmm26
.endm

fn sweep
    push rax
    begin_sweep
    cmp r13, rbp
    je .Lsw_done
.Lsw_outer:
    call insert_minima
    cmp dword ptr [r15+H_STACKN], 0
    je 2f
    call horizontals
2:
    cmp dword ptr [r15+H_SEGEND], SEGS
    je .Lsw_dispatch
    call convert_segments
.Lsw_dispatch:
    mov [r15+H_BOTY], r13
    mov rax, 0x8000000000000000
    cmp rbp, rax
    je .Lsw_done
    mov r13, rbp
    cmp r14, 8
    ja .Lwd_beam
    test r14, r14
    jz .Lsw_empty
    cmp r14, 4
    jbe .Ln4_load
.Ln8_load:
    vmovdqa64 zmm20, [r15+BXC]
    vmovdqa64 zmm21, [r15+BYC]
    vmovdqa64 zmm22, [r15+TYC]
    vmovdqa64 zmm23, [r15+DXC]
    vmovdqa64 zmm27, [r15+N1C]
    vmovdqa64 zmm28, [r15+N2C]
    vmovq xmm19, r13
.p2align 5
.Ln8_beam:
    vpbroadcastq zmm16, xmm19
    vpsubq zmm0, zmm16, zmm21
    vcvtqq2pd zmm0, zmm0
    vmulpd zmm0, zmm0, zmm23
    vcvtpd2qq zmm0, zmm0
    vpaddq zmm0, zmm0, zmm20
    vmovdqa64 [r15+CXC], zmm0
    vpcmpeqq k1, zmm22, zmm16
    valignq zmm1, zmm0, zmm25, 7
    vmovdqa64 zmm22{k1}, zmm27
    vmovdqa64 zmm27{k1}, zmm28
    vpcmpgtq k2, zmm1, zmm0
    top_max_8 22
    kmovb ebx, k1
    kortestb k2, k2
    jnz .Ln8_unsorted
    test ebx, ebx
    jz .Ln8_next
.Ln8_event:
    tzcnt edi, ebx
    mov ecx, edi
    shl ecx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Ln8_max
    movsxd r9, dword ptr [r15+rcx+COLD+DIR]
    lea rdx, [rax+r9]
    lea r10, [rdx+r9*2]
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+rdx]
    mov r8, [r15+rax]
    mov [r15+rcx+COLD+VTOP], edx
    blsi eax, ebx
    kmovb k5, eax
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    vpbroadcastq zmm20{k5}, xmm0
    vmovdqa64 zmm21{k5}, zmm16
    vbroadcastsd zmm23{k5}, xmm3
    vpbroadcastq zmm28{k5}, [r15+r10+8]
    mov esi, [r15+rdi*4+OREC]
    mov r9d, [r15+rcx+COLD+META]
    mov rdx, [r15+rdx+8]
    blsr ebx, ebx
    test r9b, M_JOIN
    jnz .Ln8_split
    test esi, esi
    jz .Ln8_cold
    append_op
.Ln8_joined:
    cmp rdx, r13
    je .Ln8_flat
    mov r9, r13
    cmp [r15+rdi*8+CXC-8], r8
    je .Ln8_left
.Ln8_right:
    mov eax, edi
    shl eax, 5
    mov edx, [r15+rax+COLD+32+VTOP]
    mov ecx, [r15+rax+COLD+VTOP]
    mov rax, r8
    sub rax, [r15+rcx]
    mov r10, [r15+rdx+8]
    sub r10, r13
    imul rax, r10
    mov r11, r13
    sub r11, [r15+rcx+8]
    mov r10, [r15+rdx]
    sub r10, r8
    imul r11, r10
    cmp rax, r11
    je .Ln8_line
    test ebx, ebx
    jnz .Ln8_event
.Ln8_next:
    vmovq rbp, xmm19
    mov eax, [r15+H_MINCUR]
    mov [r15+H_BOTY], r13
    cmp rbp, [r15+rax+MY]
    jle .Ln8_minimum
    mov r13, rbp
    jmp .Ln8_beam
.Ln8_cold:
    cmp rdx, r13
    je .Ln8_flat
    test ebx, ebx
    jnz .Ln8_event
    jmp .Ln8_next
.Ln8_left:
    cmp dword ptr [r15+rdi*4+OREC-4], 0
    je .Ln8_right
    call flush_8
    dec rdi
    mov r9, r13
    xor edx, edx
    call try_join_left
    inc rdi
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Ln8_right
    test ebx, ebx
    jnz .Ln8_event
    jmp .Ln8_next
.Ln8_line:
    lea rax, [rdi+1]
    cmp rax, r14
    jae 1f
    cmp dword ptr [r15+rax*4+OREC], 0
    je 1f
    call flush_8
    mov r9, r13
    mov esi, 1
    mov edx, 1
    call try_join
1:
    test ebx, ebx
    jnz .Ln8_event
    jmp .Ln8_next
.Ln8_minimum:
    call flush_8
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Lsw_outer
    mov rbp, rcx
    jmp .Lsw_dispatch
.Ln8_split:
    test esi, esi
    jz 1f
    append_op
1:
    mov r9, r13
    call split
    mov ecx, edi
    shl rcx, 5
    mov edx, [r15+rcx+COLD+VTOP]
    mov rdx, [r15+rdx+8]
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Ln8_joined
    jmp .Ln8_cold
.Ln8_flat:
    call flush_8
    call trim
    call push_horz
    inc edi
    jmp .Lsw_generic_from
.Ln8_max:
    lea rdx, [rdi+1]
    cmp rdx, r14
    jae .Ln8_slow
    cmp [r15+rcx+COLD+32+VTOP], eax
    jne .Ln8_slow
    mov r9d, [r15+rcx+COLD+META]
    or r9d, [r15+rcx+COLD+32+META]
    test r9b, M_JOIN
    jnz .Ln8_slow
    mov r8, [r15+rax]
    mov r9, r13
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 1f
    call add_max
1:
    mov eax, edi
    shl eax, 5
    vmovdqu64 zmm0, [r15+rax+COLD+64]
    vmovdqu64 zmm1, [r15+rax+COLD+128]
    vmovdqu64 zmm2, [r15+rax+COLD+192]
    vmovdqu64 [r15+rax+COLD+0], zmm0
    vmovdqu64 [r15+rax+COLD+64], zmm1
    vmovdqu64 [r15+rax+COLD+128], zmm2
    mov edx, 3
    shlx edx, edx, edi
    andn ebx, edx, ebx
    shr ebx, 2
    not edx
    kmovb k5, edx
    vmovdqa64 zmm0, zmm24
    vpcompressq zmm0{k5}, zmm20
    vmovdqa64 zmm20, zmm0
    vmovdqa64 zmm0, zmm26
    vpcompressq zmm0{k5}, zmm21
    vmovdqa64 zmm21, zmm0
    vmovdqa64 zmm0, zmm25
    vpcompressq zmm0{k5}, zmm22
    vmovdqa64 zmm22, zmm0
    vmovdqa64 zmm0, zmm26
    vpcompressq zmm0{k5}, zmm23
    vmovdqa64 zmm23, zmm0
    vmovdqa64 zmm0, zmm25
    vpcompressq zmm0{k5}, zmm27
    vmovdqa64 zmm27, zmm0
    vmovdqa64 zmm0, zmm25
    vpcompressq zmm0{k5}, zmm28
    vmovdqa64 zmm28, zmm0
    vmovdqa64 zmm0, zmm24
    vmovdqa64 zmm1, [r15+CXC]
    vpcompressq zmm0{k5}, zmm1
    vmovdqa64 [r15+CXC], zmm0
    close_owners 2
    top_max_8 22
    sub r14, 2
    test ebx, ebx
    jnz .Ln8_event
    jmp .Ln8_next
.Ln8_slow:
    call flush_8
    jmp .Lsw_generic_from
.Ln8_unsorted:
    call flush_8
    kmovb ecx, k2
    one_swap ecx, .Ln8_many
    swap_bits
    lea rax, [rip+c_swaps]
    mov ecx, edi
    shl ecx, 6
    vmovdqa64 zmm0, [rax+rcx]
    vpermq zmm20, zmm0, zmm20
    vpermq zmm21, zmm0, zmm21
    vpermq zmm22, zmm0, zmm22
    vpermq zmm23, zmm0, zmm23
    vpermq zmm27, zmm0, zmm27
    vpermq zmm28, zmm0, zmm28
    test ebx, ebx
    jnz .Ln8_event
    jmp .Ln8_next
.Ln8_many:
    call intersect
    jmp .Ln8_load
.Ln4_load:
    vmovdqa64 ymm20, [r15+BXC]
    vmovdqa64 ymm21, [r15+BYC]
    vmovdqa64 ymm22, [r15+TYC]
    vmovdqa64 ymm23, [r15+DXC]
    vmovdqa64 ymm27, [r15+N1C]
    vmovdqa64 ymm28, [r15+N2C]
    vmovq xmm19, r13
.p2align 5
.Ln4_beam:
    vpbroadcastq ymm16, xmm19
    vpsubq ymm0, ymm16, ymm21
    vcvtqq2pd ymm0, ymm0
    vmulpd ymm0, ymm0, ymm23
    vcvtpd2qq ymm0, ymm0
    vpaddq ymm0, ymm0, ymm20
    vmovdqa64 [r15+CXC], ymm0
    vpcmpeqq k1, ymm22, ymm16
    valignq ymm1, ymm0, ymm25, 3
    vmovdqa64 ymm22{k1}, ymm27
    vmovdqa64 ymm27{k1}, ymm28
    vpcmpgtq k2, ymm1, ymm0
    top_max_4 22
    kmovb ebx, k1
    kortestb k2, k2
    jnz .Ln4_unsorted
    test ebx, ebx
    jz .Ln4_next
.Ln4_event:
    tzcnt edi, ebx
    mov ecx, edi
    shl ecx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Ln4_max
    movsxd r9, dword ptr [r15+rcx+COLD+DIR]
    lea rdx, [rax+r9]
    lea r10, [rdx+r9*2]
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+rdx]
    mov r8, [r15+rax]
    mov [r15+rcx+COLD+VTOP], edx
    blsi eax, ebx
    kmovb k5, eax
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    vpbroadcastq ymm20{k5}, xmm0
    vmovdqa64 ymm21{k5}, ymm16
    vbroadcastsd ymm23{k5}, xmm3
    vpbroadcastq ymm28{k5}, [r15+r10+8]
    mov esi, [r15+rdi*4+OREC]
    mov r9d, [r15+rcx+COLD+META]
    mov rdx, [r15+rdx+8]
    blsr ebx, ebx
    test r9b, M_JOIN
    jnz .Ln4_split
    test esi, esi
    jz .Ln4_cold
    append_op
.Ln4_joined:
    cmp rdx, r13
    je .Ln4_flat
    mov r9, r13
    cmp [r15+rdi*8+CXC-8], r8
    je .Ln4_left
.Ln4_right:
    mov eax, edi
    shl eax, 5
    mov edx, [r15+rax+COLD+32+VTOP]
    mov ecx, [r15+rax+COLD+VTOP]
    mov rax, r8
    sub rax, [r15+rcx]
    mov r10, [r15+rdx+8]
    sub r10, r13
    imul rax, r10
    mov r11, r13
    sub r11, [r15+rcx+8]
    mov r10, [r15+rdx]
    sub r10, r8
    imul r11, r10
    cmp rax, r11
    je .Ln4_line
    test ebx, ebx
    jnz .Ln4_event
.Ln4_next:
    vmovq rbp, xmm19
    mov eax, [r15+H_MINCUR]
    mov [r15+H_BOTY], r13
    cmp rbp, [r15+rax+MY]
    jle .Ln4_minimum
    mov r13, rbp
    jmp .Ln4_beam
.Ln4_cold:
    cmp rdx, r13
    je .Ln4_flat
    test ebx, ebx
    jnz .Ln4_event
    jmp .Ln4_next
.Ln4_left:
    cmp dword ptr [r15+rdi*4+OREC-4], 0
    je .Ln4_right
    call flush_4
    dec rdi
    mov r9, r13
    xor edx, edx
    call try_join_left
    inc rdi
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Ln4_right
    test ebx, ebx
    jnz .Ln4_event
    jmp .Ln4_next
.Ln4_line:
    lea rax, [rdi+1]
    cmp rax, r14
    jae 1f
    cmp dword ptr [r15+rax*4+OREC], 0
    je 1f
    call flush_4
    mov r9, r13
    mov esi, 1
    mov edx, 1
    call try_join
1:
    test ebx, ebx
    jnz .Ln4_event
    jmp .Ln4_next
.Ln4_minimum:
    call flush_4
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Lsw_outer
    mov rbp, rcx
    jmp .Lsw_dispatch
.Ln4_split:
    test esi, esi
    jz 1f
    append_op
1:
    mov r9, r13
    call split
    mov ecx, edi
    shl rcx, 5
    mov edx, [r15+rcx+COLD+VTOP]
    mov rdx, [r15+rdx+8]
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Ln4_joined
    jmp .Ln4_cold
.Ln4_flat:
    call flush_4
    call trim
    call push_horz
    inc edi
    jmp .Lsw_generic_from
.Ln4_max:
    lea rdx, [rdi+1]
    cmp rdx, r14
    jae .Ln4_slow
    cmp [r15+rcx+COLD+32+VTOP], eax
    jne .Ln4_slow
    mov r9d, [r15+rcx+COLD+META]
    or r9d, [r15+rcx+COLD+32+META]
    test r9b, M_JOIN
    jnz .Ln4_slow
    mov r8, [r15+rax]
    mov r9, r13
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 1f
    call add_max
1:
    mov eax, edi
    shl eax, 5
    vmovdqu64 zmm0, [r15+rax+COLD+64]
    vmovdqu64 [r15+rax+COLD+0], zmm0
    mov edx, 3
    shlx edx, edx, edi
    andn ebx, edx, ebx
    shr ebx, 2
    not edx
    kmovb k5, edx
    vmovdqa64 ymm0, ymm24
    vpcompressq ymm0{k5}, ymm20
    vmovdqa64 ymm20, ymm0
    vmovdqa64 ymm0, ymm26
    vpcompressq ymm0{k5}, ymm21
    vmovdqa64 ymm21, ymm0
    vmovdqa64 ymm0, ymm25
    vpcompressq ymm0{k5}, ymm22
    vmovdqa64 ymm22, ymm0
    vmovdqa64 ymm0, ymm26
    vpcompressq ymm0{k5}, ymm23
    vmovdqa64 ymm23, ymm0
    vmovdqa64 ymm0, ymm25
    vpcompressq ymm0{k5}, ymm27
    vmovdqa64 ymm27, ymm0
    vmovdqa64 ymm0, ymm25
    vpcompressq ymm0{k5}, ymm28
    vmovdqa64 ymm28, ymm0
    vmovdqa64 ymm0, ymm24
    vmovdqa64 ymm1, [r15+CXC]
    vpcompressq ymm0{k5}, ymm1
    vmovdqa64 [r15+CXC], ymm0
    xor eax, eax
    test edi, edi
    mov ecx, 2
    cmovz eax, ecx
    mov edx, 3
    cmp edi, 2
    mov ecx, 1
    cmove edx, ecx
    mov eax, [r15+rax*4+OREC]
    mov edx, [r15+rdx*4+OREC]
    mov [r15+OREC], eax
    mov [r15+OREC+4], edx
    top_max_4 22
    sub r14, 2
    test ebx, ebx
    jnz .Ln4_event
    jmp .Ln4_next
.Ln4_slow:
    call flush_4
    jmp .Lsw_generic_from
.Ln4_unsorted:
    call flush_4
    kmovb ecx, k2
    one_swap ecx, .Ln4_many
    swap_bits
    lea rax, [rip+c_swaps]
    mov ecx, edi
    shl ecx, 6
    vmovdqa ymm0, [rax+rcx]
    vpermq ymm20, ymm0, ymm20
    vpermq ymm21, ymm0, ymm21
    vpermq ymm22, ymm0, ymm22
    vpermq ymm23, ymm0, ymm23
    vpermq ymm27, ymm0, ymm27
    vpermq ymm28, ymm0, ymm28
    test ebx, ebx
    jnz .Ln4_event
    jmp .Ln4_next
.Ln4_many:
    call intersect
    jmp .Ln4_load

.p2align 5
.Lwd_beam:
    beam_positions
    kortestb k4, k4
    jnz .Lwd_unsorted
    cmp r14, 24
    jbe .Lwd_events
    dec dword ptr [r15+H_COOL]
    jns .Lwd_events
    call wide_bounds
    vcvtsi2sd xmm0, xmm15, rbp
    vucomisd xmm0, xmm20
    ja .Lwd_lazy
    mov eax, [r15+H_WAIT]
    mov [r15+H_COOL], eax
    lea ecx, [rax+rax]
    mov edx, 64
    cmp ecx, edx
    cmova ecx, edx
    mov [r15+H_WAIT], ecx
.Lwd_events:
    test rbx, rbx
    jz .Lwd_group_done
.Lwd_event:
    tzcnt rdi, rbx
    mov rax, [r15+H_GROUP]
    shl rax, 6
    sub rax, [r15+H_SHIFT]
    add rdi, rax
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Lwd_max
    movsxd r9, dword ptr [r15+rcx+COLD+DIR]
    lea rdx, [rax+r9]
    lea r11, [rdx+r9*2]
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+rdx]
    mov r8, [r15+rax]
    mov [r15+rcx+COLD+VTOP], edx
    mov r10d, edi
    and r10d, 7
    mov eax, 1
    shlx eax, eax, r10d
    kmovb k5, eax
    mov r10, rdi
    and r10, -8
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    vmovdqa64 zmm8, [r15+r10*8+TYC]
    vmovdqa64 zmm9, [r15+r10*8+N1C]
    vmovdqa64 zmm4, [r15+r10*8+N2C]
    vmovdqa64 zmm5, [r15+r10*8+BXC]
    vmovdqa64 zmm6, [r15+r10*8+BYC]
    vmovdqa64 zmm7, [r15+r10*8+DXC]
    vmovdqa64 zmm8{k5}, zmm9
    vmovdqa64 zmm9{k5}, zmm4
    vpbroadcastq zmm4{k5}, [r15+r11+8]
    vpbroadcastq zmm5{k5}, xmm0
    vmovdqa64 zmm6{k5}, zmm16
    vbroadcastsd zmm7{k5}, xmm3
    vmovdqa64 [r15+r10*8+TYC], zmm8
    vmovdqa64 [r15+r10*8+N1C], zmm9
    vmovdqa64 [r15+r10*8+N2C], zmm4
    vmovdqa64 [r15+r10*8+BXC], zmm5
    vmovdqa64 [r15+r10*8+BYC], zmm6
    vmovdqa64 [r15+r10*8+DXC], zmm7
    mov esi, [r15+rdi*4+OREC]
    mov r9d, [r15+rcx+COLD+META]
    mov rdx, [r15+rdx+8]
    blsr rbx, rbx
    test r9b, M_JOIN
    jnz .Lwd_split
    test esi, esi
    jz .Lwd_cold
    append_op
.Lwd_joined:
    cmp rdx, r13
    je .Lwd_flat
    cmp rbp, rdx
    cmovl rbp, rdx
    mov r9, r13
    cmp [r15+rdi*8+CXC-8], r8
    je .Lwd_left
.Lwd_right:
    mov eax, edi
    shl rax, 5
    mov edx, [r15+rax+COLD+32+VTOP]
    mov ecx, [r15+rax+COLD+VTOP]
    mov rax, r8
    sub rax, [r15+rcx]
    mov r10, [r15+rdx+8]
    sub r10, r13
    imul rax, r10
    mov r11, r13
    sub r11, [r15+rcx+8]
    mov r10, [r15+rdx]
    sub r10, r8
    imul r11, r10
    cmp rax, r11
    je .Lwd_line
.Lwd_after:
    test rbx, rbx
    jnz .Lwd_event
.Lwd_group_done:
    mov rax, [r15+H_GROUP]
    inc rax
    cmp rax, [r15+H_GROUPS]
    jae .Lwd_next
    mov [r15+H_GROUP], rax
    mov rbx, [r15+rax*8+H_SPOT]
    test rbx, rbx
    jnz .Lwd_event
    jmp .Lwd_group_done
.Lwd_cold:
    cmp rdx, r13
    je .Lwd_flat
    cmp rbp, rdx
    cmovl rbp, rdx
    jmp .Lwd_after
.Lwd_left:
    cmp dword ptr [r15+rdi*4+OREC-4], 0
    je .Lwd_right
    dec rdi
    mov r9, r13
    xor edx, edx
    call try_join_left
    inc rdi
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Lwd_right
    jmp .Lwd_after
.Lwd_line:
    lea rax, [rdi+1]
    cmp rax, r14
    jae .Lwd_after
    cmp dword ptr [r15+rax*4+OREC], 0
    je .Lwd_after
    mov r9, r13
    mov esi, 1
    mov edx, 1
    call try_join
    jmp .Lwd_after
.Lwd_split:
    test esi, esi
    jz 1f
    append_op
1:
    mov r9, r13
    call split
    mov ecx, edi
    shl rcx, 5
    mov edx, [r15+rcx+COLD+VTOP]
    mov rdx, [r15+rdx+8]
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Lwd_joined
    jmp .Lwd_cold
.Lwd_flat:
    call trim
    call push_horz
    inc rdi
    jmp .Lsw_tops_from
.Lwd_max:
    lea rdx, [rdi+1]
    cmp rdx, r14
    jae .Lwd_slow
    cmp [r15+rcx+COLD+32+VTOP], eax
    jne .Lwd_slow
    mov r9d, [r15+rcx+COLD+META]
    or r9d, [r15+rcx+COLD+32+META]
    test r9b, M_JOIN
    jnz .Lwd_slow
    blsr rdx, rbx
    jz .Lwd_slow
    mov rbx, rdx
    blsr rbx, rbx
    mov r8, [r15+rax]
    mov r9, r13
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 1f
    call add_max
1:
    call erase2
    add qword ptr [r15+H_SHIFT], 2
    jmp .Lwd_after
.Lwd_slow:
    jmp .Lsw_tops_from
.Lwd_next:
    mov eax, [r15+H_MINCUR]
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Lsw_outer
    cmp rbp, rcx
    cmovl rbp, rcx
    mov [r15+H_BOTY], r13
    cmp r14, 8
    jbe .Lsw_dispatch
    mov r13, rbp
    jmp .Lwd_beam
.Lwd_unsorted:
    find_descents
    cmp r8d, r9d
    jne .Lwd_many
    mov edi, r8d
    mov rax, [r15+rdi*8+CXC-8]
    cmp rax, [r15+rdi*8+CXC+8]
    jg .Lwd_many
    mov rax, [r15+rdi*8+CXC]
    cmp rax, [r15+rdi*8+CXC-16]
    jl .Lwd_many
    mov esi, edi
    dec edi
    call node_point
    call cross
    joins_after_cross
    mov eax, edi
    shr eax, 6
    lea ecx, [rdi+1]
    test ecx, 63
    jz .Lwd_beam
    mov rcx, [r15+rax*8+H_SPOT]
    shrx rdx, rcx, rdi
    mov rsi, rdx
    shr rsi, 1
    xor rdx, rsi
    and edx, 1
    lea edx, [rdx+rdx*2]
    shlx rdx, rdx, rdi
    xor rcx, rdx
    mov [r15+rax*8+H_SPOT], rcx
    mov rbx, [r15+H_SPOT]
    jmp .Lwd_events
.Lwd_many:
    call intersect
    jmp .Lwd_beam

.Lwd_lazy:
    mov dword ptr [r15+H_RUN], 0
    test rbx, rbx
    jz .Lwl_group_done
    jmp .Lwl_event
.p2align 5
.Lwl_beam:
    beam_tops
    test rbx, rbx
    jnz .Lwl_event
    jmp .Lwl_group_done
.Lwl_event:
    tzcnt rdi, rbx
    mov rax, [r15+H_GROUP]
    shl rax, 6
    sub rax, [r15+H_SHIFT]
    add rdi, rax
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Lwl_max
    movsxd r9, dword ptr [r15+rcx+COLD+DIR]
    lea rdx, [rax+r9]
    lea r11, [rdx+r9*2]
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+rdx]
    mov r8, [r15+rax]
    mov [r15+rcx+COLD+VTOP], edx
    mov r10d, edi
    and r10d, 7
    mov eax, 1
    shlx eax, eax, r10d
    kmovb k5, eax
    mov r10, rdi
    and r10, -8
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    vmovdqa64 zmm8, [r15+r10*8+TYC]
    vmovdqa64 zmm9, [r15+r10*8+N1C]
    vmovdqa64 zmm4, [r15+r10*8+N2C]
    vmovdqa64 zmm5, [r15+r10*8+BXC]
    vmovdqa64 zmm6, [r15+r10*8+BYC]
    vmovdqa64 zmm7, [r15+r10*8+DXC]
    vmovdqa64 zmm8{k5}, zmm9
    vmovdqa64 zmm9{k5}, zmm4
    vpbroadcastq zmm4{k5}, [r15+r11+8]
    vpbroadcastq zmm5{k5}, xmm0
    vmovdqa64 zmm6{k5}, zmm16
    vbroadcastsd zmm7{k5}, xmm3
    vmovdqa64 [r15+r10*8+TYC], zmm8
    vmovdqa64 [r15+r10*8+N1C], zmm9
    vmovdqa64 [r15+r10*8+N2C], zmm4
    vmovdqa64 [r15+r10*8+BXC], zmm5
    vmovdqa64 [r15+r10*8+BYC], zmm6
    vmovdqa64 [r15+r10*8+DXC], zmm7
    mov esi, [r15+rdi*4+OREC]
    mov r9d, [r15+rcx+COLD+META]
    mov rdx, [r15+rdx+8]
    blsr rbx, rbx
    test r9b, M_JOIN
    jnz .Lwl_split
    test esi, esi
    jz .Lwl_cold
    append_op
.Lwl_joined:
    cmp rdx, r13
    je .Lwl_flat
    cmp rbp, rdx
    cmovl rbp, rdx
    mov r9, r13
    neighbour_bounds
    test eax, 1
    jnz .Lwl_close
.Lwl_right:
    mov eax, edi
    shl rax, 5
    mov edx, [r15+rax+COLD+32+VTOP]
    mov ecx, [r15+rax+COLD+VTOP]
    mov rax, r8
    sub rax, [r15+rcx]
    mov r10, [r15+rdx+8]
    sub r10, r13
    imul rax, r10
    mov r11, r13
    sub r11, [r15+rcx+8]
    mov r10, [r15+rdx]
    sub r10, r8
    imul r11, r10
    cmp rax, r11
    je .Lwl_line
.Lwl_after:
    test rbx, rbx
    jnz .Lwl_event
.Lwl_group_done:
    mov rax, [r15+H_GROUP]
    inc rax
    cmp rax, [r15+H_GROUPS]
    jae .Lwl_next
    mov [r15+H_GROUP], rax
    mov rbx, [r15+rax*8+H_SPOT]
    test rbx, rbx
    jnz .Lwl_event
    jmp .Lwl_group_done
.Lwl_cold:
    cmp rdx, r13
    je .Lwl_flat
    cmp rbp, rdx
    cmovl rbp, rdx
    neighbour_bounds
    jmp .Lwl_after
.Lwl_left:
    cmp dword ptr [r15+rdi*4+OREC-4], 0
    je .Lwl_right
    dec rdi
    mov r9, r13
    xor edx, edx
    call try_join_left
    inc rdi
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Lwl_right
    jmp .Lwl_after
.Lwl_line:
    lea rax, [rdi+1]
    cmp rax, r14
    jae .Lwl_after
    cmp dword ptr [r15+rax*4+OREC], 0
    je .Lwl_after
    mov r9, r13
    mov esi, 1
    mov edx, 1
    call try_join
    jmp .Lwl_after
.Lwl_split:
    test esi, esi
    jz 1f
    append_op
1:
    mov r9, r13
    call split
    mov ecx, edi
    shl rcx, 5
    mov edx, [r15+rcx+COLD+VTOP]
    mov rdx, [r15+rdx+8]
    cmp dword ptr [r15+rdi*4+OREC], 0
    jne .Lwl_joined
    jmp .Lwl_cold
.Lwl_flat:
    call trim
    call push_horz
    call fill_x
    inc rdi
    jmp .Lsw_tops_from
.Lwl_max:
    lea rdx, [rdi+1]
    cmp rdx, r14
    jae .Lwl_slow
    cmp [r15+rcx+COLD+32+VTOP], eax
    jne .Lwl_slow
    mov r9d, [r15+rcx+COLD+META]
    or r9d, [r15+rcx+COLD+32+META]
    test r9b, M_JOIN
    jnz .Lwl_slow
    blsr rdx, rbx
    jz .Lwl_slow
    mov rbx, rdx
    blsr rbx, rbx
    mov r8, [r15+rax]
    mov r9, r13
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 1f
    call add_max
1:
    call erase2
    add qword ptr [r15+H_SHIFT], 2
    call pair_bound
    jmp .Lwl_after
.Lwl_slow:
    call fill_x
    jmp .Lsw_tops_from
.Lwl_close:
    mov rax, r13
    sub rax, [r15+rdi*8+BYC-8]
    vcvtsi2sd xmm0, xmm15, rax
    vmulsd xmm0, xmm0, [r15+rdi*8+DXC-8]
    vcvtsd2si rax, xmm0
    add rax, [r15+rdi*8+BXC-8]
    mov [r15+rdi*8+CXC-8], rax
    mov [r15+rdi*8+CXC], r8
    cmp rax, r8
    jne .Lwl_right
    jmp .Lwl_left
.Lwl_next:
    mov eax, [r15+H_MINCUR]
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Lwl_minimum
    cmp rbp, rcx
    cmovl rbp, rcx
    mov [r15+H_BOTY], r13
    cmp r14, 8
    jbe .Lsw_dispatch
    mov r13, rbp
    inc dword ptr [r15+H_RUN]
    vcvtsi2sd xmm0, xmm15, rbp
    vucomisd xmm0, xmm20
    ja .Lwl_beam
    cmp dword ptr [r15+H_RUN], 3
    jb .Lwl_short
    mov dword ptr [r15+H_WAIT], 4
    jmp .Lwd_beam
.Lwl_short:
    mov eax, [r15+H_WAIT]
    mov [r15+H_COOL], eax
    lea ecx, [rax+rax]
    mov edx, 64
    cmp ecx, edx
    cmova ecx, edx
    mov [r15+H_WAIT], ecx
    jmp .Lwd_beam
.Lwl_minimum:
    call fill_x
    jmp .Lsw_outer

.Lsw_generic_from:
    call lowest_top
.Lsw_tops_from:
    call tops_from
    cmp dword ptr [r15+H_STACKN], 0
    je 1f
    call horizontals
    jmp .Lsw_outer
1:
    mov eax, [r15+H_MINCUR]
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Lsw_outer
    cmp rbp, rcx
    cmovl rbp, rcx
    jmp .Lsw_dispatch
.Lsw_empty:
    mov rax, 0x8000000000000000
    mov rbp, rax
    jmp .Lsw_outer
.Lsw_done:
    mov dword ptr [r15+H_CLEAN], 1
    pop rax
    ret
endfn sweep

fn clear_extra
    vpxor xmm0, xmm0, xmm0
    vmovdqu64 [r15+rdi*4+RX], zmm0
    ret
endfn clear_extra

fn own_ring
    mov edx, [r15+rcx+RPTS]
    mov eax, edx
1:
    mov [r15+rax+OREC_], ecx
    mov eax, [r15+rax+ONEXT]
    cmp eax, edx
    jne 1b
    ret
endfn own_ring

fn push_split
    mov ecx, [r15+H_SPLITEND]
    mov [r15+rcx], eax
    mov dword ptr [r15+rcx+4], 0
    lea eax, [rcx+8]
    capacity eax, SPLITS+8*MAXM
    mov [r15+H_SPLITEND], eax
    mov eax, [r15+rdx*4+RX+XTAIL]
    mov [r15+rdx*4+RX+XTAIL], ecx
    test eax, eax
    jz 1f
    mov [r15+rax+4], ecx
    ret
1:
    mov [r15+rdx*4+RX+XHEAD], ecx
    ret
endfn push_split

fn point_in
    mov eax, 2
    cmp r9, 48
    jb 9f
    vmovdqu xmm15, [r8-16]
    vmovdqu xmm0, [r8+r9-16]
    vmovdqu [r8-16], xmm0
    vpbroadcastq zmm4, r10
    vpbroadcastq zmm5, r11
    xor ecx, ecx
    xor esi, esi
    xor edi, edi
.p2align 5
1:
    vmovdqu64 zmm0, [r8+rcx]
    vmovdqu64 zmm1, [r8+rcx+64]
    vmovdqu64 zmm2, [r8+rcx-16]
    vmovdqu64 zmm3, [r8+rcx+48]
    vpunpckhqdq zmm6, zmm0, zmm1
    vpunpckhqdq zmm7, zmm2, zmm3
    mov eax, 255
    mov rdx, r9
    sub rdx, rcx
    cmp rdx, 128
    jae 2f
    shr edx, 4
    lea rax, [rip+c_tails]
    movzx eax, byte ptr [rax+rdx]
2:
    kmovb k7, eax
    vpcmpgtq k1{k7}, zmm5, zmm7
    vpcmpgtq k2{k7}, zmm5, zmm6
    vpcmpeqq k3{k7}, zmm6, zmm5
    kxorb k4, k1, k2
    kxorb k6, k3, k7
    kortestb k6, k6
    setnz al
    or dil, al
    kortestb k4, k3
    jz 6f
    vpunpcklqdq zmm8, zmm0, zmm1
    vpunpcklqdq zmm9, zmm2, zmm3
    vpcmpeqq k5{k3}, zmm8, zmm4
    kortestb k5, k5
    jnz 20f
    vpcmpgtq k1, zmm9, zmm4
    vpcmpgtq k2, zmm8, zmm4
    vpcmpeqq k5{k3}, zmm7, zmm5
    kxorb k6, k1, k2
    ktestb k5, k6
    jnz 20f
    vpcmpgtq k3{k4}, zmm4, zmm9
    vpcmpgtq k3{k3}, zmm4, zmm8
    kmovb eax, k3
    popcnt eax, eax
    xor esi, eax
    kandb k1, k1, k2
    korb k1, k1, k3
    kandnb k1, k1, k4
    kmovb ebx, k1
    test ebx, ebx
    jz 6f
3:
    tzcnt eax, ebx
    lea rdx, [rip+c_order]
    movzx eax, byte ptr [rdx+rax]
    shl eax, 4
    lea r14, [r8+rcx]
    add r14, rax
    mov rax, [r14+8]
    sub rax, [r14-8]
    mov rdx, r10
    sub rdx, [r14]
    imul rdx
    mov r12, rax
    mov r13, rdx
    mov rax, [r14]
    sub rax, [r14-16]
    mov rdx, r11
    sub rdx, [r14+8]
    imul rdx
    sub rax, r12
    sbb rdx, r13
    or rax, rdx
    jz 20f
    mov rax, [r14-8]
    cmp rax, r11
    setl al
    shr rdx, 63
    cmp al, dl
    sete al
    movzx eax, al
    xor esi, eax
    blsr ebx, ebx
    jnz 3b
6:
    sub rcx, -128
    cmp rcx, r9
    jb 1b
    vmovdqu [r8-16], xmm15
    test edi, edi
    mov eax, 2
    jz 9f
    and esi, 1
    sub eax, esi
9:
    ret
20:
    mov eax, 1
    test edi, edi
    jnz 21f
    vmovdqu64 zmm0, [r8]
22:
    lea rdx, [r8+r9]
    mov rax, r8
23:
    cmp [rax+8], r11
    jne 21f
    add rax, 16
    cmp rax, rdx
    jb 23b
    vmovdqu [r8-16], xmm15
    mov eax, 2
    ret
21:
    vmovdqu [r8-16], xmm15
    xor eax, eax
    ret
endfn point_in

fn flatten
    mov ecx, edx
    mov r9, r8
1:
    vmovdqu xmm0, [r15+rcx]
    mov ecx, [r15+rcx+ONEXT]
    vmovdqu [r9], xmm0
    add r9, 16
    cmp ecx, edx
    jne 1b
    sub r9, r8
    ret
endfn flatten

fn clean_copy
    mov r9, r8
    mov ecx, edx
1:
    mov eax, [r15+rcx+ONEXT]
    cmp eax, edx
    je 3f
    mov esi, [r15+rcx+OPREV]
    mov r10, [r15+rcx]
    cmp r10, [r15+rax]
    jne 2f
    cmp r10, [r15+rsi]
    je 21f
2:
    mov r10, [r15+rcx+8]
    cmp r10, [r15+rax+8]
    jne 3f
    cmp r10, [r15+rsi+8]
    jne 3f
21:
    mov ecx, eax
    jmp 1b
3:
    mov esi, ecx
    vmovdqu xmm0, [r15+rcx]
    vmovdqu [r9], xmm0
    add r9, 16
    mov ecx, [r15+rcx+ONEXT]
4:
    cmp ecx, edx
    je 7f
    mov eax, [r15+rcx+ONEXT]
    mov r10, [r15+rcx]
    cmp r10, [r15+rax]
    jne 5f
    cmp r10, [r15+rsi]
    je 6f
5:
    mov r10, [r15+rcx+8]
    cmp r10, [r15+rax+8]
    jne 51f
    cmp r10, [r15+rsi+8]
    je 6f
51:
    vmovdqu xmm0, [r15+rcx]
    vmovdqu [r9], xmm0
    add r9, 16
    mov esi, ecx
6:
    mov ecx, eax
    jmp 4b
7:
    sub r9, r8
    ret
endfn clean_copy

.macro midpoint lo, hi, dst
    mov rax, \lo
    add rax, \hi
    mov rcx, rax
    shr rcx, 63
    add rax, rcx
    sar rax, 1
    mov \dst, rax
.endm

fn lists_contain
    lea r8, [r15+FLATX+64]
    push rax
    push rdx
    call flatten
    pop rdx
    pop rax
endfn lists_contain
fn ring_contains
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push rax
    push rdx
    mov ebp, eax
    mov dword ptr [r15+H_LAST], 0
1:
    mov r10, [r15+rbp]
    mov r11, [r15+rbp+8]
    call point_in
    test eax, eax
    jz 2f
    cmp eax, [r15+H_LAST]
    je 8f
    mov [r15+H_LAST], eax
2:
    mov ebp, [r15+rbp+ONEXT]
    cmp ebp, [rsp+8]
    jne 1b
    mov edx, [rsp]
    lea r8, [r15+FLATX+64]
    call clean_copy
    lea rax, [r8+r9+64]
    mov [r15+H_T0], rax
    mov rax, r8
    push r8
    push r9
    mov edx, [rsp+24]
    mov r8, [r15+H_T0]
    call clean_copy
    lea rax, [r8+r9]
    mov [r15+H_T1], rax
    pop r9
    pop r8
    mov dword ptr [r15+H_LAST], 0
    mov rbp, [r15+H_T0]
3:
    mov r10, [rbp]
    mov r11, [rbp+8]
    call point_in
    test eax, eax
    jz 4f
    cmp eax, [r15+H_LAST]
    je 8f
    mov [r15+H_LAST], eax
4:
    add rbp, 16
    cmp rbp, [r15+H_T1]
    jb 3b
    mov eax, 2
    cmp dword ptr [r15+H_LAST], 1
    jne 8f
    mov rbp, [r15+H_T0]
    vmovdqu xmm0, [rbp]
    vmovdqa xmm1, xmm0
5:
    vmovdqu xmm2, [rbp]
    vpminsq xmm0, xmm0, xmm2
    vpmaxsq xmm1, xmm1, xmm2
    add rbp, 16
    cmp rbp, [r15+H_T1]
    jb 5b
    vmovdqu [r15+H_T2], xmm0
    vmovdqu [r15+H_BOX], xmm1
    midpoint [r15+H_T2], [r15+H_BOX], r10
    midpoint [r15+H_T3], [r15+H_BOX+8], r11
    call point_in
8:
    pop rdx
    pop rcx
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    cmp eax, 1
    sete al
    test al, al
    ret
endfn ring_contains

fn check_bounds
    cmp dword ptr [r15+rbx*4+RX+XCNT], 0
    jne 8f
    cmp dword ptr [r15+rbx+RPTS], 0
    je 9f
    mov rax, [r15+H_OUTPEND]
    mov rcx, [r15+H_OUTCEND]
    push rax
    push rcx
    call ring_fast
    pop rcx
    pop rax
    cmp rcx, [r15+H_OUTCEND]
    je 9f
    mov edx, [rcx]
    mov [r15+rbx*4+RX+XCNT], edx
    lea r8, [r15+OUTC]
    sub rcx, r8
    shr ecx, 2
    mov [r15+rbx*4+RX+XINDEX], ecx
    mov rcx, rax
    sub rcx, r15
    mov [r15+rbx*4+RX+XPATH], ecx
    vmovdqu xmm0, [rax]
    vinserti32x4 ymm0, ymm0, xmm0, 1
    vinserti64x4 zmm0, zmm0, ymm0, 1
    vmovdqa64 zmm1, zmm0
    shl rdx, 4
    add rdx, rax
1:
    lea rcx, [rax+64]
    cmp rcx, rdx
    ja 2f
    vmovdqu64 zmm2, [rax]
    vpminsq zmm0, zmm0, zmm2
    vpmaxsq zmm1, zmm1, zmm2
    mov rax, rcx
    jmp 1b
2:
    cmp rax, rdx
    jae 3f
    vmovdqu xmm2, [rax]
    vinserti32x4 zmm2, zmm0, xmm2, 0
    vpminsq zmm0, zmm0, zmm2
    vinserti32x4 zmm2, zmm1, xmm2, 0
    vmovdqu xmm2, [rax]
    vpmaxsq xmm3, xmm1, xmm2
    vinserti32x4 zmm1, zmm1, xmm3, 0
    add rax, 16
    jmp 2b
3:
    vextracti64x4 ymm2, zmm0, 1
    vpminsq ymm0, ymm0, ymm2
    vextracti128 xmm2, ymm0, 1
    vpminsq xmm0, xmm0, xmm2
    vextracti64x4 ymm2, zmm1, 1
    vpmaxsq ymm1, ymm1, ymm2
    vextracti128 xmm2, ymm1, 1
    vpmaxsq xmm1, xmm1, xmm2
    vmovdqu [r15+rbx*4+RX+XLEFT], xmm0
    vmovdqu [r15+rbx*4+RX+XRIGHT], xmm1
8:
    mov eax, 1
    test eax, eax
    ret
9:
    xor eax, eax
    ret
endfn check_bounds

fn holds
    vmovdqu xmm0, [r15+rdx*4+RX+XLEFT]
    vmovdqu xmm1, [r15+rdx*4+RX+XRIGHT]
    vpcmpgtq k1, xmm0, [r15+rbx*4+RX+XLEFT]
    vmovdqu xmm2, [r15+rbx*4+RX+XRIGHT]
    vpcmpgtq k2, xmm2, xmm1
    kortestb k1, k2
    jnz 1f
    mov r8d, [r15+rdx*4+RX+XPATH]
    add r8, r15
    mov r9d, [r15+rdx*4+RX+XCNT]
    shl r9, 4
    mov eax, [r15+rbx+RPTS]
    mov edx, [r15+rdx+RPTS]
    jmp ring_contains
1:
    xor eax, eax
    ret
endfn holds

fn check_built
    push rbx
    mov ebx, edx
    push rdx
    call check_bounds
    pop rdx
    pop rbx
    ret
endfn check_built

fn check_splits
    push rbp
    mov ebp, [r15+rdx*4+RX+XHEAD]
1:
    test ebp, ebp
    jz 8f
    mov edx, [r15+rbp]
    cmp dword ptr [r15+rdx+RPTS], 0
    jne 2f
    cmp dword ptr [r15+rdx*4+RX+XHEAD], 0
    je 2f
    cmp [r15+rdx*4+RX+XSEEN], ebx
    je 2f
    mov [r15+rdx*4+RX+XSEEN], ebx
    push rdx
    call check_splits
    pop rdx
    jnz 9f
2:
    mov ecx, edx
    call real_rec
    mov edx, ecx
    test edx, edx
    jz 7f
    cmp edx, ebx
    je 7f
    cmp [r15+rdx*4+RX+XSEEN], ebx
    je 7f
    mov [r15+rdx*4+RX+XSEEN], ebx
    cmp dword ptr [r15+rdx*4+RX+XHEAD], 0
    je 3f
    push rdx
    call check_splits
    pop rdx
    jnz 9f
3:
    call check_built
    jz 7f
    push rdx
    call holds
    pop rdx
    jz 7f
    mov ecx, edx
4:
    test ecx, ecx
    jz 5f
    cmp ecx, ebx
    je 6f
    mov ecx, [r15+rcx+ROWN]
    jmp 4b
6:
    mov ecx, [r15+rbx+ROWN]
    mov [r15+rdx+ROWN], ecx
5:
    mov [r15+rbx+ROWN], edx
    jmp 9f
7:
    mov ebp, [r15+rbp+4]
    jmp 1b
8:
    pop rbp
    xor eax, eax
    ret
9:
    pop rbp
    mov eax, 1
    test eax, eax
    ret
endfn check_splits

fn place_rec
    cmp dword ptr [r15+rbx*4+RX+XNODE], 0
    jne 9f
    vmovdqu xmm0, [r15+rbx*4+RX+XLEFT]
    vmovdqu xmm1, [r15+rbx*4+RX+XRIGHT]
    vpcmpgtq k1, xmm1, xmm0
    kmovb eax, k1
    cmp eax, 3
    jne 9f
1:
    mov edx, [r15+rbx+ROWN]
    test edx, edx
    jz 5f
    cmp dword ptr [r15+rdx*4+RX+XHEAD], 0
    je 2f
    call check_splits
    jnz 5f
2:
    mov edx, [r15+rbx+ROWN]
    cmp dword ptr [r15+rdx+RPTS], 0
    je 3f
    call check_built
    jz 3f
    call holds
    jnz 5f
3:
    mov edx, [r15+rbx+ROWN]
    mov edx, [r15+rdx+ROWN]
    mov [r15+rbx+ROWN], edx
    jmp 1b
5:
    mov edx, [r15+rbx+ROWN]
    xor eax, eax
    test edx, edx
    jz 7f
    cmp dword ptr [r15+rdx*4+RX+XNODE], 0
    jne 6f
    push rbx
    mov ebx, edx
    call place_rec
    pop rbx
    mov edx, [r15+rbx+ROWN]
6:
    mov eax, [r15+rdx*4+RX+XNODE]
7:
    mov ecx, [r15+H_NTREE]
    mov edx, [r15+rbx*4+RX+XINDEX]
    mov [r15+rcx*8+TREE], edx
    mov [r15+rcx*8+TREE+4], eax
    inc ecx
    mov [r15+H_NTREE], ecx
    mov [r15+rbx*4+RX+XNODE], ecx
9:
    ret
endfn place_rec

fn clear_extras
    mov eax, [r15+H_RECEND]
    mov ecx, RECS
    vpxor xmm0, xmm0, xmm0
1:
    vmovdqu64 [r15+rcx*4+RX], zmm0
    add ecx, 16
    cmp ecx, eax
    jb 1b
    ret
endfn clear_extras

fn process_joins
    push rbx
    mov ebx, JOINS
1:
    cmp ebx, [r15+H_JOINEND]
    jae 9f
    mov r8d, [r15+rbx]
    mov r9d, [r15+rbx+4]
    add ebx, 8
    mov ecx, [r15+r8+OREC_]
    call real_rec
    mov esi, ecx
    mov ecx, [r15+r9+OREC_]
    call real_rec
    mov r10d, [r15+r8+ONEXT]
    mov r11d, [r15+r9+OPREV]
    mov [r15+r8+ONEXT], r9d
    mov [r15+r9+OPREV], r8d
    mov [r15+r10+OPREV], r11d
    mov [r15+r11+ONEXT], r10d
    cmp ecx, esi
    je 2f
    mov dword ptr [r15+rcx+RPTS], 0
    cmp dword ptr [r15+H_TREE], 0
    jne 7f
    mov [r15+rcx+ROWN], esi
    jmp 1b
7:
    mov edi, ecx
    mov eax, ecx
    mov edx, esi
    call set_owner
    mov ecx, [r15+rdi*4+RX+XHEAD]
    mov dword ptr [r15+rdi*4+RX+XHEAD], 0
    mov dword ptr [r15+rdi*4+RX+XTAIL], 0
8:
    test ecx, ecx
    jz 1b
    mov eax, [r15+rcx]
    mov ecx, [r15+rcx+4]
    cmp eax, esi
    je 8b
    push rcx
    mov edx, esi
    call push_split
    pop rcx
    jmp 8b
2:
    mov edi, [r15+H_RECEND]
    lea eax, [rdi+16]
    capacity eax, RECS+16*MAXR
    mov [r15+H_RECEND], eax
    mov [r15+rdi+RPTS], r10d
    mov [r15+rdi+ROWN], esi
    mov dword ptr [r15+rdi+RACT], 0
    mov eax, r10d
3:
    mov [r15+rax+OREC_], edi
    mov eax, [r15+rax+ONEXT]
    cmp eax, r10d
    jne 3b
    mov eax, [r15+rsi+RPTS]
    cmp [r15+rax+OREC_], edi
    jne 4f
    mov [r15+rsi+RPTS], r8d
    mov [r15+r8+OREC_], esi
4:
    cmp dword ptr [r15+H_TREE], 0
    je 1b
    call clear_extra
    push rsi
    push rdi
    mov eax, [r15+rsi+RPTS]
    mov edx, [r15+rdi+RPTS]
    call lists_contain
    pop rdi
    pop rsi
    jz 5f
    mov eax, [r15+rsi+RPTS]
    mov edx, [r15+rdi+RPTS]
    mov [r15+rsi+RPTS], edx
    mov [r15+rdi+RPTS], eax
    mov ecx, esi
    call own_ring
    mov ecx, edi
    call own_ring
    jmp 6f
5:
    push rsi
    push rdi
    mov eax, [r15+rdi+RPTS]
    mov edx, [r15+rsi+RPTS]
    call lists_contain
    pop rdi
    pop rsi
    jnz 6f
    mov eax, [r15+rsi+ROWN]
    mov [r15+rdi+ROWN], eax
6:
    mov eax, edi
    mov edx, esi
    call push_split
    jmp 1b
9:
    pop rbx
    ret
endfn process_joins

fn near_points
    vmovdqu xmm0, [r15+rcx]
    vpsubq xmm0, xmm0, [r15+rdx]
    vpabsq xmm0, xmm0
    vpsrlq xmm0, xmm0, 1
    vptest xmm0, xmm0
    ret
endfn near_points

fn tiny_ring
    mov r10d, [r15+rax+ONEXT]
    mov r11d, [r15+rax+OPREV]
    mov ecx, r11d
    mov edx, r10d
    call near_points
    jz 1f
    mov ecx, eax
    call near_points
    jz 1f
    mov edx, r11d
    call near_points
1:
    ret
endfn tiny_ring

fn valid_ring
    test eax, eax
    jz 8f
    mov ecx, [r15+rax+ONEXT]
    cmp ecx, eax
    je 8f
    mov edx, [r15+rax+OPREV]
    cmp ecx, edx
    je 8f
    cmp [r15+rcx+ONEXT], edx
    jne 9f
    call tiny_ring
    jz 8f
9:
    mov ecx, 1
    test ecx, ecx
    ret
8:
    xor ecx, ecx
    ret
endfn valid_ring

fn segments_cross
    vmovdqu xmm0, [r15+r8]
    vmovdqu xmm1, [r15+r9]
    vmovdqu xmm2, [r15+r10]
    vmovdqu xmm3, [r15+r11]
    vpsubq xmm1, xmm1, xmm0
    vpsubq xmm3, xmm3, xmm2
    vpsubq xmm0, xmm0, xmm2
    vcvtqq2pd xmm1, xmm1
    vcvtqq2pd xmm3, xmm3
    vcvtqq2pd xmm0, xmm0
    vpermilpd xmm4, xmm1, 1
    vpermilpd xmm5, xmm3, 1
    vmulpd xmm2, xmm4, xmm3
    vhsubpd xmm2, xmm2, xmm2
    vmulpd xmm5, xmm0, xmm5
    vmulpd xmm4, xmm0, xmm4
    vhsubpd xmm4, xmm5, xmm4
    vmovddup xmm5, [rip+c_absmask]
    vandnpd xmm1, xmm5, xmm2
    vandpd xmm2, xmm2, xmm5
    vxorpd xmm4, xmm4, xmm1
    vxorpd xmm3, xmm3, xmm3
    vcmpltpd xmm3, xmm3, xmm4
    vcmpltpd xmm2, xmm4, xmm2
    vandpd xmm2, xmm2, xmm3
    vmovmskpd eax, xmm2
    cmp eax, 3
    ret
endfn segments_cross

fn ring_area
    vxorpd xmm0, xmm0, xmm0
    mov ecx, eax
1:
    mov edx, [r15+rcx+OPREV]
    mov r8, [r15+rdx+OY]
    add r8, [r15+rcx+OY]
    mov r9, [r15+rdx+OX]
    sub r9, [r15+rcx+OX]
    vcvtsi2sd xmm1, xmm3, r8
    vcvtsi2sd xmm2, xmm3, r9
    vmulsd xmm1, xmm1, xmm2
    vaddsd xmm0, xmm0, xmm1
    mov ecx, [r15+rcx+ONEXT]
    cmp ecx, eax
    jne 1b
    vmulsd xmm0, xmm0, [rip+c_half]
    ret
endfn ring_area

.macro shoelace_term dst, y1, y2, x1, x2
    mov rax, \y1
    add rax, \y2
    mov rcx, \x1
    sub rcx, \x2
    vcvtsi2sd \dst, xmm7, rax
    vcvtsi2sd xmm6, xmm7, rcx
    vmulsd \dst, \dst, xmm6
.endm

fn split_op
    push rbp
    push r13
    push r14
    mov ebp, [r15+rdi+OPREV]
    mov r13d, [r15+rdi+ONEXT]
    mov r14d, [r15+r13+ONEXT]
    mov [r15+rbx+RPTS], ebp
    vmovdqu xmm0, [r15+rbp]
    vmovdqu xmm1, [r15+rdi]
    vmovdqu xmm2, [r15+r13]
    vmovdqu xmm3, [r15+r14]
    vpsubq xmm4, xmm1, xmm0
    vpsubq xmm5, xmm3, xmm2
    vpsubq xmm6, xmm0, xmm2
    vcvtqq2pd xmm4, xmm4
    vcvtqq2pd xmm5, xmm5
    vcvtqq2pd xmm6, xmm6
    vpermilpd xmm7, xmm4, 1
    vmulpd xmm7, xmm7, xmm5
    vhsubpd xmm7, xmm7, xmm7
    vpermilpd xmm8, xmm5, 1
    vmulpd xmm8, xmm8, xmm6
    vhsubpd xmm8, xmm8, xmm8
    vxorpd xmm9, xmm9, xmm9
    vxorpd xmm3, xmm3, xmm3
    vucomisd xmm7, xmm9
    je 2f
    vdivsd xmm8, xmm8, xmm7
    vmovdqa xmm3, xmm0
    vucomisd xmm9, xmm8
    jae 2f
    vmovdqa xmm3, xmm1
    vucomisd xmm8, [rip+c_one]
    jae 2f
    vmovddup xmm8, xmm8
    vmulpd xmm8, xmm8, xmm4
    vcvtqq2pd xmm3, xmm0
    vaddpd xmm3, xmm3, xmm8
    vcvttpd2qq xmm3, xmm3
2:
    vmovdqu [r15+H_T0], xmm3
    mov eax, ebp
    call ring_area
    vmovapd xmm5, xmm0
    vandpd xmm4, xmm5, [rip+c_absmask]
    vucomisd xmm4, [rip+c_two]
    jae 3f
    mov dword ptr [r15+rbx+RPTS], 0
    jmp 9f
3:
    mov r8, [r15+H_T0]
    mov r9, [r15+H_T0+8]
    shoelace_term xmm0, [r15+r13+8], r9, [r15+r13], r8
    shoelace_term xmm1, r9, [r15+rdi+8], r8, [r15+rdi]
    shoelace_term xmm2, [r15+rdi+8], [r15+r13+8], [r15+rdi], [r15+r13]
    vaddsd xmm0, xmm0, xmm1
    vaddsd xmm0, xmm0, xmm2
    vandpd xmm3, xmm0, [rip+c_absmask]
    cmp [r15+rbp], r8
    jne 4f
    cmp [r15+rbp+8], r9
    je 5f
4:
    cmp [r15+r14], r8
    jne 6f
    cmp [r15+r14+8], r9
    jne 6f
5:
    mov [r15+r14+OPREV], ebp
    mov [r15+rbp+ONEXT], r14d
    jmp 7f
6:
    mov [r15+r12], r8
    mov [r15+r12+8], r9
    mov eax, [r15+rbp+OREC_]
    mov [r15+r12+OREC_], eax
    mov dword ptr [r15+r12+OHORZ], 0
    mov [r15+r12+OPREV], ebp
    mov [r15+r12+ONEXT], r14d
    mov [r15+r14+OPREV], r12d
    mov [r15+rbp+ONEXT], r12d
    add r12d, 32
    capacity r12d, OPS+32*MAXN
7:
    vucomisd xmm3, [rip+c_one]
    jb 9f
    vucomisd xmm3, xmm4
    ja 8f
    vxorpd xmm9, xmm9, xmm9
    vucomisd xmm0, xmm9
    seta al
    vucomisd xmm5, xmm9
    seta cl
    cmp al, cl
    jne 9f
8:
    mov eax, [r15+H_RECEND]
    lea ecx, [rax+16]
    capacity ecx, RECS+16*MAXR
    mov [r15+H_RECEND], ecx
    mov ecx, [r15+rbx+ROWN]
    mov [r15+rax+ROWN], ecx
    mov dword ptr [r15+rax+RACT], 0
    mov [r15+rax+RPTS], r12d
    mov [r15+rdi+OREC_], eax
    mov [r15+r13+OREC_], eax
    mov [r15+r12], r8
    mov [r15+r12+8], r9
    mov [r15+r12+OREC_], eax
    mov dword ptr [r15+r12+OHORZ], 0
    mov [r15+r12+OPREV], r13d
    mov [r15+r12+ONEXT], edi
    mov [r15+rdi+OPREV], r12d
    mov [r15+r13+ONEXT], r12d
    mov r13d, r12d
    add r12d, 32
    capacity r12d, OPS+32*MAXN
    cmp dword ptr [r15+H_TREE], 0
    je 9f
    mov edi, eax
    call clear_extra
    push rdi
    push rsi
    mov eax, ebp
    mov edx, r13d
    call lists_contain
    pop rsi
    pop rdi
    mov eax, edi
    mov edx, ebx
    jz 1f
    mov eax, ebx
    mov edx, edi
1:
    call push_split
9:
    pop r14
    pop r13
    pop rbp
    ret
endfn split_op

fn fix_ring
    mov edi, [r15+rbx+RPTS]
    mov eax, [r15+rdi+ONEXT]
    mov eax, [r15+rax+ONEXT]
    cmp eax, [r15+rdi+OPREV]
    je 9f
1:
    mov r8d, [r15+rdi+OPREV]
    mov r9d, edi
    mov r10d, [r15+rdi+ONEXT]
    mov r11d, [r15+r10+ONEXT]
    call segments_cross
    je 3f
    mov edi, r10d
2:
    cmp edi, [r15+rbx+RPTS]
    jne 1b
    ret
3:
    mov r10d, r11d
    mov r11d, [r15+r11+ONEXT]
    call segments_cross
    jne 4f
    mov eax, edi
    call dup_before
    mov ecx, [r15+rax+ONEXT]
    mov edi, ecx
    mov ecx, [r15+rcx+ONEXT]
    mov ecx, [r15+rcx+ONEXT]
    vmovdqu xmm0, [r15+rcx]
    vmovdqu [r15+rax], xmm0
    jmp 2b
4:
    mov eax, [r15+rbx+RPTS]
    cmp edi, eax
    je 5f
    cmp [r15+rdi+ONEXT], eax
    jne 6f
5:
    mov eax, [r15+rax+OPREV]
    mov [r15+rbx+RPTS], eax
6:
    call split_op
    mov edi, [r15+rbx+RPTS]
    test edi, edi
    jz 9f
    mov eax, [r15+rdi+ONEXT]
    mov eax, [r15+rax+ONEXT]
    cmp eax, [r15+rdi+OPREV]
    jne 1b
9:
    ret
endfn fix_ring

fn clean_ring
    push rbp
    push r13
    push r14
    mov eax, [r15+rbx+RPTS]
    call valid_ring
    jz 8f
    mov ebp, eax
    mov edi, eax
1:
    mov r13d, [r15+rdi+OPREV]
    mov r14d, [r15+rdi+ONEXT]
    mov rax, [r15+rdi+OY]
    sub rax, [r15+r13+OY]
    mov rcx, [r15+r14+OX]
    sub rcx, [r15+rdi+OX]
    imul rcx
    mov r8, rax
    mov r9, rdx
    mov rax, [r15+rdi+OX]
    sub rax, [r15+r13+OX]
    mov rcx, [r15+r14+OY]
    sub rcx, [r15+rdi+OY]
    imul rcx
    cmp rax, r8
    jne 2f
    cmp rdx, r9
    je 4f
2:
    mov edi, r14d
    cmp edi, ebp
    jne 1b
    pop r14
    pop r13
    pop rbp
    jmp fix_ring
4:
    cmp dword ptr [r15+H_PRES], 0
    je 5f
    vmovdqu xmm0, [r15+rdi]
    vpsubq xmm1, xmm0, [r15+r13]
    vptest xmm1, xmm1
    jz 5f
    vmovdqu xmm2, [r15+r14]
    vpsubq xmm2, xmm2, xmm0
    vptest xmm2, xmm2
    jz 5f
    vcvtqq2pd xmm1, xmm1
    vcvtqq2pd xmm2, xmm2
    vmulpd xmm1, xmm1, xmm2
    vhaddpd xmm1, xmm1, xmm1
    vxorpd xmm2, xmm2, xmm2
    vucomisd xmm2, xmm1
    jbe 2b
5:
    cmp edi, [r15+rbx+RPTS]
    jne 6f
    mov [r15+rbx+RPTS], r13d
6:
    mov [r15+r13+ONEXT], r14d
    mov [r15+r14+OPREV], r13d
    mov edi, r14d
    mov ebp, r14d
    mov eax, r14d
    call valid_ring
    jnz 1b
8:
    mov dword ptr [r15+rbx+RPTS], 0
    pop r14
    pop r13
    pop rbp
    ret
endfn clean_ring

fn emit
    mov eax, [r15+rbx+RPTS]
    test eax, eax
    jz 9f
    mov ecx, [r15+rax+ONEXT]
    cmp ecx, eax
    je 9f
    cmp ecx, [r15+rax+OPREV]
    je 9f
    mov esi, OPREV
    cmp dword ptr [r15+H_REV], 0
    jne 1f
    mov esi, ONEXT
    mov eax, ecx
1:
    add rsi, r15
    mov rdi, [r15+H_OUTPEND]
    mov r11, rdi
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov [rdi], r8
    mov [rdi+8], r9
    add rdi, 16
    mov ecx, [rsi+rax]
2:
    cmp ecx, eax
    je 3f
    mov rdx, [r15+rcx]
    mov r10, [r15+rcx+8]
    mov [rdi], rdx
    mov [rdi+8], r10
    xor r8, rdx
    xor r9, r10
    or r8, r9
    lea r9, [rdi+16]
    cmovnz rdi, r9
    mov r8, rdx
    mov r9, r10
    mov ecx, [rsi+rcx]
    jmp 2b
3:
    mov rcx, rdi
    sub rcx, r11
    shr rcx, 4
    cmp rcx, 3
    jne 4f
    mov r8d, [r15+rax+ONEXT]
    mov r8d, [r15+r8+ONEXT]
    cmp r8d, [r15+rax+OPREV]
    jne 4f
    push r11
    call tiny_ring
    pop r11
    jz 9f
    mov ecx, 3
4:
    mov rax, [r15+H_OUTCEND]
    mov [rax], ecx
    add rax, 4
    mov [r15+H_OUTCEND], rax
    mov [r15+H_OUTPEND], rdi
    mov rax, rdi
    sub rax, r15
    capacity rax, OUTP+16*MAXN-64
9:
    ret
endfn emit

.macro cut_point
    mov eax, [r15+H_CUTS]
    mov [r15+rax*4+CUTS], edx
    inc eax
    mov [r15+H_CUTS], eax
    mov dword ptr [r15+H_CUT], -1
.endm

fn in_line
    mov rax, [r9]
    sub rax, [r8]
    mov rcx, [r10+8]
    sub rcx, [r9+8]
    imul rcx
    mov rcx, rax
    mov rsi, rdx
    mov rax, [r9+8]
    sub rax, [r8+8]
    mov rdx, [r10]
    sub rdx, [r9]
    imul rdx
    cmp rax, rcx
    jne 1f
    cmp rdx, rsi
1:
    ret
endfn in_line

fn ring_fast
    mov eax, [r15+rbx+RPTS]
    mov ecx, [r15+rax+ONEXT]
    mov rdi, [r15+H_OUTPEND]
    mov r11, rdi
    lea r8, [r15+IDS]
    lea r9, [r15+FLATX+8*MAXN]
    lea r10, [r15+FLATY+8*MAXN]
    cmp eax, ecx
    je .Lrf_gone
.p2align 5
1:
    vmovdqu xmm0, [r15+rcx]
    vmovdqu [rdi], xmm0
    mov [r8], ecx
    add rdi, 16
    add r8, 4
    cmp ecx, eax
    je 2f
    vmovdqu xmm1, [r15+rax]
    mov edx, [r15+rcx+ONEXT]
    sub r9, 16
    sub r10, 4
    vmovdqu [r9], xmm1
    mov [r10], eax
    mov esi, eax
    mov eax, [r15+rax+OPREV]
    mov ecx, edx
    cmp edx, esi
    jne 1b
2:
    lea rdx, [r15+FLATX+8*MAXN]
    sub rdx, r9
    jz 4f
    xor eax, eax
3:
    vmovdqu xmm0, [r9+rax]
    vmovdqu [rdi+rax], xmm0
    mov ecx, [r10]
    mov [r8], ecx
    add r10, 4
    add r8, 4
    add rax, 16
    cmp rax, rdx
    jb 3b
    add rdi, rdx
4:
    mov rsi, rdi
    sub rsi, r11
    cmp rsi, 48
    jbe .Lrf_three
    vmovdqu xmm15, [r11-16]
    mov dword ptr [r15+H_CUT], 0
.Lrf_check:
    vmovdqu xmm0, [r11+rsi-16]
    vmovdqu [r11-16], xmm0
    cmp rsi, 192
    jb 2f
    vmovdqu64 zmm0, [r11]
    vmovdqu64 zmm1, [r11+64]
    vmovdqu64 zmm2, [r11+128]
    vmovdqu64 [rdi], zmm0
    vmovdqu64 [rdi+64], zmm1
    vmovdqu64 [rdi+128], zmm2
    jmp 4f
2:
    xor eax, eax
3:
    vmovdqu xmm0, [r11+rax]
    vmovdqu [rdi+rax], xmm0
    add eax, 16
    cmp eax, 160
    jb 3b
4:
    vbroadcastsd zmm30, [rip+c_absmask]
    vbroadcastsd zmm29, [rip+c_close]
    vpxorq zmm28, zmm28, zmm28
    kxorb k7, k7, k7
    kxorb k6, k6, k6
    xor ecx, ecx
    lea r8, [r15+LINES]
.p2align 5
5:
    vmovdqu64 zmm0, [r11+rcx]
    vmovdqu64 zmm1, [r11+rcx+64]
    vmovdqu64 zmm2, [r11+rcx+16]
    vmovdqu64 zmm3, [r11+rcx+80]
    vmovdqu64 zmm4, [r11+rcx-16]
    vmovdqu64 zmm5, [r11+rcx+48]
    vmovdqu64 zmm10, [r11+rcx+32]
    vmovdqu64 zmm11, [r11+rcx+96]
    vpsubq zmm6, zmm0, zmm4
    vpsubq zmm7, zmm1, zmm5
    vpsubq zmm8, zmm2, zmm0
    vpsubq zmm9, zmm3, zmm1
    vpsubq zmm10, zmm10, zmm2
    vpsubq zmm11, zmm11, zmm3
    vpsubq zmm12, zmm4, zmm2
    vpsubq zmm13, zmm5, zmm3
    vcvtqq2pd zmm6, zmm6
    vcvtqq2pd zmm7, zmm7
    vcvtqq2pd zmm8, zmm8
    vcvtqq2pd zmm9, zmm9
    vcvtqq2pd zmm10, zmm10
    vcvtqq2pd zmm11, zmm11
    vcvtqq2pd zmm12, zmm12
    vcvtqq2pd zmm13, zmm13
    vunpcklpd zmm0, zmm6, zmm7
    vunpckhpd zmm1, zmm6, zmm7
    vunpcklpd zmm2, zmm8, zmm9
    vunpckhpd zmm3, zmm8, zmm9
    vunpcklpd zmm4, zmm10, zmm11
    vunpckhpd zmm5, zmm10, zmm11
    vunpcklpd zmm6, zmm12, zmm13
    vunpckhpd zmm7, zmm12, zmm13
    vmulpd zmm8, zmm0, zmm3
    vmulpd zmm9, zmm1, zmm2
    vsubpd zmm9, zmm8, zmm9
    vandpd zmm9, zmm9, zmm30
    vandpd zmm8, zmm8, zmm30
    vmulpd zmm8, zmm8, zmm29
    vcmppd k1, zmm9, zmm8, 2
    vmulpd zmm8, zmm1, zmm4
    vmulpd zmm9, zmm5, zmm0
    vsubpd zmm8, zmm8, zmm9
    vmulpd zmm9, zmm6, zmm5
    vmulpd zmm10, zmm7, zmm4
    vsubpd zmm9, zmm9, zmm10
    vmulpd zmm10, zmm6, zmm1
    vmulpd zmm11, zmm7, zmm0
    vsubpd zmm10, zmm10, zmm11
    vandnpd zmm11, zmm30, zmm8
    vandpd zmm8, zmm8, zmm30
    vxorpd zmm9, zmm9, zmm11
    vxorpd zmm10, zmm10, zmm11
    vcmppd k2, zmm28, zmm9, 1
    vcmppd k2{k2}, zmm9, zmm8, 1
    vcmppd k2{k2}, zmm28, zmm10, 1
    vcmppd k2{k2}, zmm10, zmm8, 1
    korb k6, k6, k1
    korb k7, k7, k2
    kmovb [r8], k1
    inc r8
    sub rcx, -128
    cmp rcx, rsi
    jb 5b
    kortestb k7, k7
    jnz .Lrf_slow
    kortestb k6, k6
    jnz .Lrf_lines
.Lrf_done:
    vmovdqu [r11-16], xmm15
    mov rax, [r15+H_OUTCEND]
    mov [r15+H_OUTPEND], rdi
    lea rcx, [rax+4]
    mov [r15+H_OUTCEND], rcx
    shr rsi, 4
    mov [rax], esi
    mov rax, rdi
    sub rax, r15
    capacity rax, OUTP+16*MAXN-1024
    mov eax, [r15+H_TREE]
    and eax, [r15+H_CUT]
    jnz .Lrf_unlink
.Lrf_flip:
    cmp dword ptr [r15+H_REV], 0
    je 7f
6:
    sub rdi, 16
    cmp r11, rdi
    jae 7f
    vmovdqu xmm0, [r11]
    vmovdqu xmm1, [rdi]
    vmovdqu [r11], xmm1
    vmovdqu [rdi], xmm0
    add r11, 16
    jmp 6b
7:
    ret
.Lrf_unlink:
    mov eax, [r15+H_CUTS]
    xor ecx, ecx
1:
    mov edx, [r15+rcx*4+CUTS]
    mov r8d, [r15+rdx+OPREV]
    mov r9d, [r15+rdx+ONEXT]
    mov [r15+r8+ONEXT], r9d
    mov [r15+r9+OPREV], r8d
    cmp [r15+rbx+RPTS], edx
    jne 2f
    mov [r15+rbx+RPTS], r8d
2:
    inc ecx
    cmp ecx, eax
    jb 1b
    jmp .Lrf_flip
.Lrf_slow:
    vmovdqu [r11-16], xmm15
.Lrf_list:
    call clean_ring
    jmp emit
.Lrf_three:
    jne .Lrf_gone
    cmp dword ptr [r15+H_PRES], 0
    jne .Lrf_list
    vmovdqu xmm0, [r11]
    vmovdqu xmm1, [r11+16]
    vmovdqu xmm2, [r11+32]
    vpsubq xmm3, xmm0, xmm1
    vpsubq xmm4, xmm1, xmm2
    vpsubq xmm5, xmm2, xmm0
    vpabsq xmm3, xmm3
    vpabsq xmm4, xmm4
    vpabsq xmm5, xmm5
    vpsrlq xmm3, xmm3, 1
    vpsrlq xmm4, xmm4, 1
    vpsrlq xmm5, xmm5, 1
    vptest xmm3, xmm3
    jz .Lrf_gone
    vptest xmm4, xmm4
    jz .Lrf_gone
    vptest xmm5, xmm5
    jz .Lrf_gone
    mov r8, r11
    lea r9, [r11+16]
    lea r10, [r11+32]
    call in_line
    je .Lrf_gone
    mov dword ptr [r15+H_CUT], 0
    vmovdqu xmm15, [r11-16]
    mov esi, 48
    jmp .Lrf_done
.Lrf_gone:
    mov dword ptr [r15+rbx+RPTS], 0
    ret
.Lrf_lines:
    cmp dword ptr [r15+H_PRES], 0
    jne .Lrf_slow
    push r12
    push r13
    push r14
    push rbp
    mov rbp, rsi
    shr rbp, 4
    cmp dword ptr [r15+H_CUT], 0
    jne 1f
    mov dword ptr [r15+H_CUTS], 0
1:
    mov dword ptr [r15+H_CUT], 0
    lea r12, [rbp-1]
    mov r13, rbp
    shl r13, 4
    add r13, r11
    lea r8, [r13-32]
    lea r9, [r13-16]
    mov r10, r11
    call in_line
    mov r14d, 0
    jne 2f
    mov edx, [r15+r12*4+IDS]
    cut_point
    dec rbp
    cmp rbp, 3
    jbe .Lrf_give_up
    dec r12
    mov r14d, 1
2:
    xor r13d, r13d
    xor edi, edi
.Lrf_next:
    cmp rdi, r12
    jae .Lrf_lap
    test r14d, r14d
    jnz 3f
    mov rax, rdi
    shr rax, 3
    movzx eax, byte ptr [r15+rax+LINES]
    lea rdx, [rip+c_lanes]
    mov ecx, edi
    and ecx, 7
    movzx ecx, byte ptr [rdx+rcx]
    bt eax, ecx
    jc 3f
    test ecx, ecx
    jnz 21f
    test eax, eax
    jnz 21f
    lea rax, [rdi+8]
    cmp rax, r12
    ja 21f
    cmp r13, rdi
    je 22f
    mov r8, rdi
    shl r8, 4
    mov r9, r13
    shl r9, 4
    vmovdqu64 zmm0, [r11+r8]
    vmovdqu64 zmm1, [r11+r8+64]
    vmovdqu ymm2, [r15+rdi*4+IDS]
    vmovdqu64 [r11+r9], zmm0
    vmovdqu64 [r11+r9+64], zmm1
    vmovdqu [r15+r13*4+IDS], ymm2
22:
    add rdi, 8
    add r13, 8
    jmp .Lrf_next
3:
    mov r9, rdi
    shl r9, 4
    add r9, r11
    lea r10, [r9+16]
    mov r8, r13
    test r13, r13
    cmovz r8, rbp
    shl r8, 4
    lea r8, [r11+r8-16]
    test r13, r13
    jnz 31f
    mov r8, r12
    shl r8, 4
    add r8, r11
31:
    call in_line
    mov r14d, 0
    jne 21f
    mov edx, [r15+rdi*4+IDS]
    cut_point
    dec rbp
    cmp rbp, 3
    jbe .Lrf_give_up
    mov r14d, 1
    inc rdi
    jmp .Lrf_next
21:
    mov r8, rdi
    shl r8, 4
    vmovdqu xmm0, [r11+r8]
    mov ecx, [r15+rdi*4+IDS]
    mov r9, r13
    shl r9, 4
    vmovdqu [r11+r9], xmm0
    mov [r15+r13*4+IDS], ecx
    inc r13
    inc rdi
    jmp .Lrf_next
.Lrf_lap:
    mov r8, r12
    shl r8, 4
    vmovdqu xmm0, [r11+r8]
    mov ecx, [r15+r12*4+IDS]
    mov r9, r13
    shl r9, 4
    vmovdqu [r11+r9], xmm0
    mov [r15+r13*4+IDS], ecx
    mov rsi, rbp
    shl rsi, 4
    lea rdi, [r11+rsi]
    pop rbp
    pop r14
    pop r13
    pop r12
    cmp dword ptr [r15+H_CUT], 0
    jne .Lrf_check
    cmp dword ptr [r15+H_CUTS], 0
    setne al
    movzx eax, al
    neg eax
    mov [r15+H_CUT], eax
    jmp .Lrf_done
.Lrf_give_up:
    pop rbp
    pop r14
    pop r13
    pop r12
    jmp .Lrf_slow
endfn ring_fast

fn count_output
    mov rax, [r15+H_OUTPEND]
    lea rcx, [r15+OUTP]
    sub rax, rcx
    shr rax, 4
    mov [r15+H_NPOINTS], rax
    mov rax, [r15+H_OUTCEND]
    lea rcx, [r15+OUTC]
    sub rax, rcx
    shr rax, 2
    mov [r15+H_NPATHS], eax
    ret
endfn count_output

fn build_paths
    push rbx
    mov ebx, RECS+16
1:
    cmp ebx, [r15+H_RECEND]
    jae 3f
    cmp dword ptr [r15+rbx+RPTS], 0
    je 2f
    cmp dword ptr [r15+H_TREE], 0
    jne 4f
    call ring_fast
2:
    add ebx, 16
    jmp 1b
4:
    call check_bounds
    jz 2b
    call place_rec
    jmp 2b
3:
    call count_output
    pop rbx
    ret
endfn build_paths

fn set_fill
    mov [r15+H_FILL], eax
    xor ecx, ecx
    cmp eax, 1
    setbe cl
    mov [r15+H_SYM], ecx
    mov ecx, 1
    mov edx, -1
    cmp eax, 3
    cmove ecx, edx
    mov [r15+H_SIGN], ecx
    ret
endfn set_fill

.set M_OPEN, 16
.set M_OEND, 32
.set V_CLIP, 1
.set V_OPEN, 2
.set V_START, 4
.set V_END, 8

fn load_open_views
    push rax
    mov [r15+H_T0], rdi
    mov [r15+H_T1], rsi
1:
    cmp qword ptr [r15+H_T1], 0
    je 2f
    mov rax, [r15+H_T0]
    mov rsi, [rax]
    mov rdx, [rax+8]
    call load_open
    add qword ptr [r15+H_T0], 16
    dec qword ptr [r15+H_T1]
    jmp 1b
2:
    pop rax
    ret
endfn load_open_views

.macro open_minimum flags
    mov rax, [r15+r9]
    mov [r11+MX], rax
    mov rax, [r15+r9+8]
    mov [r11+MY], rax
    mov eax, r9d
    mov [r11+MVB], eax
    or eax, \flags
    mov [r11+MVF], eax
    mov [r11+MMB], ebp
    add r11, 32
.endm

fn load_open
    cmp rdx, 2
    jb 99f
    mov eax, [r15+H_PTSEND]
    lea rcx, [rdx+4]
    shl rcx, 4
    add rcx, rax
    capacity rcx, PTS+16*MAXN
    mov r11d, [r15+H_NMIN]
    lea rcx, [rdx+4]
    shl rcx, 5
    add rcx, r11
    capacity rcx, MINS+32*MAXM
    lea rdi, [r15+rax+16]
    shl rdx, 4
    add rdx, rsi
    vmovdqu xmm0, [rsi]
    vmovdqu [rdi], xmm0
    lea rcx, [rdi+16]
    add rsi, 16
    mov r8, [rdi]
    mov r9, [rdi+8]
1:
    mov rax, [rsi]
    mov r10, [rsi+8]
    add rsi, 16
    mov [rcx], rax
    mov [rcx+8], r10
    xor r8, rax
    xor r9, r10
    or r8, r9
    lea r9, [rcx+16]
    cmovnz rcx, r9
    mov r8, rax
    mov r9, r10
    cmp rsi, rdx
    jb 1b
    mov rdx, rcx
    sub rdx, rdi
    cmp rdx, 32
    jb 99f
    vmovdqu xmm0, [rcx-16]
    vmovdqu [rdi-16], xmm0
    vmovdqu xmm0, [rdi]
    vmovdqu [rcx], xmm0
    mov r8d, [r15+H_NLOADS]
    lea r9d, [r8+1]
    capacity r9d, MAXR
    mov [r15+H_NLOADS], r9d
    shl r8, 4
    mov r9, rdi
    sub r9, r15
    mov [r15+r8+LOADS], r9d
    mov eax, edx
    shr eax, 4
    mov [r15+r8+LOADS+4], eax
    mov dword ptr [r15+r8+LOADS+8], 2
    lea rax, [rcx+16]
    sub rax, r15
    mov [r15+H_PTSEND], eax
    add r11, r15
    mov r10, [rdi+8]
    lea rsi, [rdi+16]
2:
    cmp [rsi+8], r10
    jne 3f
    add rsi, 16
    cmp rsi, rcx
    jb 2b
    jmp 31f
3:
    jl 31f
    xor r8d, r8d
    lea ebp, [r9+1]
    jmp 4f
31:
    mov r8d, 1
    xor ebp, ebp
    open_minimum V_OPEN+V_START
4:
    lea rdx, [rcx-16]
    mov r10, [rdi+8]
5:
    cmp rdi, rdx
    jae 8f
    mov rax, [rdi+24]
    cmp rax, r10
    mov r10, rax
    jg 6f
    jl 7f
51:
    add rdi, 16
    jmp 5b
6:
    test r8d, r8d
    jz 51b
    xor r8d, r8d
    mov rbp, rdi
    sub rbp, r15
    mov [r11-32+MMF], ebp
    jmp 51b
7:
    test r8d, r8d
    jnz 51b
    mov r8d, 1
    mov r9, rdi
    sub r9, r15
    open_minimum V_OPEN
    jmp 51b
8:
    mov r9, rdi
    sub r9, r15
    test r8d, r8d
    jz 9f
    or r9d, 1
    mov [r11-32+MMF], r9d
    jmp 91f
9:
    open_minimum V_OPEN+V_END
    mov dword ptr [r11-32+MMF], 0
91:
    sub r11, r15
    mov [r15+H_NMIN], r11d
99:
    ret
endfn load_open

fn start_open
    mov eax, [r15+H_RECEND]
    lea ecx, [rax+16]
    capacity ecx, RECS+16*MAXR
    mov [r15+H_RECEND], ecx
    mov ecx, edi
    shl rcx, 5
    xor edx, edx
    cmp dword ptr [r15+rcx+COLD+WDX], 0
    setg dl
    or edx, eax
    mov [r15+rdi*4+OREC], edx
start_ring:
    mov [r15+rax+RPTS], r12d
    mov dword ptr [r15+rax+ROWN], 0
    mov dword ptr [r15+rax+RACT], 1
    mov [r15+r12+OX], r8
    mov [r15+r12+OY], r9
    mov [r15+r12+ONEXT], r12d
    mov [r15+r12+OPREV], r12d
    mov [r15+r12+OREC_], eax
    mov dword ptr [r15+r12+OHORZ], 0
    add r12d, 32
    capacity r12d, OPS+32*MAXN
    ret
endfn start_open

fn start_open_pair
    mov eax, [r15+H_RECEND]
    lea ecx, [rax+16]
    capacity ecx, RECS+16*MAXR
    mov [r15+H_RECEND], ecx
    mov ecx, edi
    shl rcx, 5
    xor edx, edx
    cmp dword ptr [r15+rcx+COLD+WDX], 0
    setg dl
    or edx, eax
    mov [r15+rdi*4+OREC], edx
    xor edx, 1
    mov [r15+rdi*4+OREC+4], edx
    jmp start_ring
endfn start_open_pair

fn add_max_open
    mov ecx, [r15+rdi*4+OREC]
    mov edx, [r15+rdi*4+OREC+4]
    test edx, edx
    jz fail_capacity
    xor edx, ecx
    test edx, 1
    jz fail_sweep
    call add_op
    mov ecx, [r15+rdi*4+OREC]
    mov edx, [r15+rdi*4+OREC+4]
    and ecx, -2
    and edx, -2
    cmp ecx, edx
    jne 2f
    mov [r15+rcx+RPTS], eax
    mov dword ptr [r15+rcx+RACT], 0
    mov qword ptr [r15+rdi*4+OREC], 0
    ret
2:
    mov ecx, edi
    shl rcx, 5
    cmp dword ptr [r15+rcx+COLD+WDX], 0
    jge 3f
    lea rsi, [rdi+1]
    jmp join_recs
3:
    mov rsi, rdi
    inc rdi
    call join_recs
    dec rdi
    ret
endfn add_max_open

fn find_partner
    mov ecx, edi
    shl rcx, 5
    mov edx, [r15+rcx+COLD+EID]
    and edx, -32
    mov r10, [r15+rdi*8+BXC]
    mov r11, [r15+rdi*8+BYC]
    lea rax, [rdi+1]
1:
    cmp rax, r14
    jae 3f
    mov ecx, eax
    shl rcx, 5
    mov ecx, [r15+rcx+COLD+EID]
    and ecx, -32
    cmp ecx, edx
    je 9f
    mov rcx, [r15+rax*8+BYC]
    cmp rcx, [r15+rax*8+TYC]
    je 2f
    cmp rcx, r11
    jne 3f
    cmp r10, [r15+rax*8+BXC]
    jne 3f
2:
    inc rax
    jmp 1b
3:
    mov rax, rdi
4:
    dec rax
    js 9f
    mov ecx, eax
    shl rcx, 5
    mov ecx, [r15+rcx+COLD+EID]
    and ecx, -32
    cmp ecx, edx
    je 9f
    mov rcx, [r15+rax*8+BYC]
    cmp rcx, [r15+rax*8+TYC]
    je 4b
    cmp rcx, r11
    jne 5f
    cmp r10, [r15+rax*8+BXC]
    je 4b
5:
    mov rax, -1
9:
    ret
endfn find_partner

fn cross_open
    push rbx
    mov ebx, edi
    shl rbx, 5
    lea rbx, [r15+rbx+COLD]
    vmovdqu ymm5, [rbx]
    vmovdqu ymm6, [rbx+32]
    mov eax, [rbx+META]
    mov ecx, [rbx+32+META]
    test eax, M_OPEN
    jnz 2f
    test ecx, M_OPEN
    jnz 3f
    mov esi, [rbx+WDX]
    mov edx, [rbx+32+WDX]
    mov eax, [rbx+WC]
    mov ecx, [rbx+32+WC]
    lea r10d, [rax+rdx]
    neg eax
    test r10d, r10d
    cmovnz eax, r10d
    mov r11d, ecx
    neg ecx
    sub r11d, esi
    cmovnz ecx, r11d
    patch_pair eax, ecx, 32
    jmp 70f
2:
    test ecx, M_OPEN
    jnz 70f
    mov eax, [rbx+32+WC]
    jmp 4f
3:
    mov eax, [rbx+WC]
    inc rdi
4:
    inc eax
    test eax, -3
    jnz 60f
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 5f
    call add_op
    mov dword ptr [r15+rdi*4+OREC], 0
    jmp 60f
5:
    mov eax, edi
    shl rax, 5
    mov eax, [r15+rax+COLD+EID]
    and eax, -32
    cmp [r15+rax+MX], r8
    jne 6f
    cmp [r15+rax+MY], r9
    jne 6f
    test dword ptr [r15+rax+MVF], V_START+V_END
    jnz 6f
    call find_partner
    test rax, rax
    js 6f
    mov edx, [r15+rax*4+OREC]
    test edx, edx
    jz 6f
    and edx, -2
    mov ecx, edi
    shl rcx, 5
    xor r10d, r10d
    cmp dword ptr [r15+rcx+COLD+WDX], 0
    setg r10b
    or r10d, edx
    mov [r15+rdi*4+OREC], r10d
    xor r10d, 1
    mov [r15+rax*4+OREC], r10d
    jmp 60f
6:
    call start_open
60:
    mov rdi, rbx
    sub rdi, r15
    sub rdi, COLD
    shr rdi, 5
70:
    rol qword ptr [r15+rdi*4+OREC], 32
    swap_columns
    pop rbx
    ret
endfn cross_open

fn advance_open
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    movsxd rdx, dword ptr [r15+rcx+COLD+DIR]
    lea r10, [rax+rdx]
    mov [r15+rcx+COLD+VTOP], r10d
    lea r11, [r10+rdx]
    add rdx, r11
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+r10]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov rax, [r15+r11+8]
    mov rdx, [r15+rdx+8]
    mov [r15+rdi*8+N1C], rax
    mov [r15+rdi*8+N2C], rdx
    mov rax, [r15+r10+8]
    mov [r15+rdi*8+BXC], r8
    mov [r15+rdi*8+CXC], r8
    mov [r15+rdi*8+BYC], r9
    mov [r15+rdi*8+TYC], rax
    cmp rax, r9
    je 1f
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    vmovsd [r15+rdi*8+DXC], xmm3
    cmp rbp, rax
    cmovl rbp, rax
    ret
1:
    test dword ptr [r15+rcx+COLD+META], M_OPEN
    jz trim
    mov rax, [rip+c_dblmax]
    mov rdx, rax
    btc rdx, 63
    cmp [r15+r10], r8
    cmovg rax, rdx
    mov [r15+rdi*8+DXC], rax
    ret
endfn advance_open

.macro squeeze1 col, fill
    vmovdqa64 zmm1, [r15+\col]
    vmovdqa64 zmm0, \fill
    vpcompressq zmm0{k5}, zmm1
    vmovdqa64 [r15+\col], zmm0
.endm

fn erase1
    cmp r14, 8
    ja 1f
    mov edx, 1
    shlx edx, edx, edi
    not edx
    kmovb k5, edx
    mov eax, edi
    shl eax, 5
    vmovdqu64 zmm0, [r15+rax+COLD+32]
    vmovdqu64 zmm1, [r15+rax+COLD+96]
    vmovdqu64 zmm2, [r15+rax+COLD+160]
    vmovdqu64 zmm3, [r15+rax+COLD+224]
    vmovdqu64 [r15+rax+COLD], zmm0
    vmovdqu64 [r15+rax+COLD+64], zmm1
    vmovdqu64 [r15+rax+COLD+128], zmm2
    vmovdqu64 [r15+rax+COLD+192], zmm3
    squeeze1 CXC, zmm24
    squeeze1 BXC, zmm24
    squeeze1 BYC, zmm26
    squeeze1 DXC, zmm26
    squeeze1 TYC, zmm25
    squeeze1 N1C, zmm25
    squeeze1 N2C, zmm25
    close_owners 1
    dec r14
    ret
1:
    close_lanes1
    mov rdx, rdi
    shl rdx, 5
    lea rax, [rdi+1]
3:
    vmovdqu64 zmm0, [r15+rdx+COLD+32]
    vmovdqu64 [r15+rdx+COLD], zmm0
    add rdx, 64
    add rax, 2
    cmp rax, r14
    jb 3b
    dec r14
    ret
endfn erase1

.macro spread1 col, fill, value
    vpexpandq zmm0{k6}{z}, [r15+\col]
    vpbroadcastq zmm0{k5}, \value
    vmovdqa64 [r15+\col], zmm0
    vmovdqa64 [r15+\col+64], \fill
.endm

fn open1
    cmp r14, 7
    ja 1f
    mov eax, 1
    shlx eax, eax, edi
    kmovb k5, eax
    knotb k6, k5
    spread1 CXC, zmm24, xmm14
    spread1 BXC, zmm24, xmm14
    spread1 BYC, zmm26, xmm15
    spread1 TYC, zmm25, xmm10
    spread1 DXC, zmm26, xmm11
    spread1 N1C, zmm25, xmm12
    spread1 N2C, zmm25, xmm13
    vpexpandd ymm0{k6}{z}, [r15+OREC]
    vmovdqu [r15+OREC], ymm0
    mov eax, edi
    shl eax, 5
    vmovdqu64 zmm0, [r15+rax+COLD]
    vmovdqu64 zmm1, [r15+rax+COLD+64]
    vmovdqu64 zmm2, [r15+rax+COLD+128]
    vmovdqu64 zmm3, [r15+rax+COLD+192]
    vmovdqu64 [r15+rax+COLD+32], zmm0
    vmovdqu64 [r15+rax+COLD+96], zmm1
    vmovdqu64 [r15+rax+COLD+160], zmm2
    vmovdqu64 [r15+rax+COLD+224], zmm3
    inc r14
    ret
1:
    part_lanes1
    mov edx, edi
    shl rdx, 5
    mov rax, r14
    shl rax, 5
3:
    cmp rax, rdx
    jle 4f
    sub rax, 64
    vmovdqu64 zmm0, [r15+rax+COLD]
    vmovdqu64 [r15+rax+COLD+32], zmm0
    jmp 3b
4:
    inc r14
    capacity r14, MAXK-16
    ret
endfn open1

fn place_new
    vpbroadcastq zmm0, r8
    xor edi, edi
3:
    vpcmpleq k1, zmm0, [r15+rdi*8+CXC]
    kortestb k1, k1
    jnz 4f
    add rdi, 8
    jmp 3b
4:
    kmovb eax, k1
    tzcnt eax, eax
    add rdi, rax
5:
    cmp rdi, r14
    jae 6f
    cmp [r15+rdi*8+CXC], r8
    jl 51f
    jg 6f
    lea rsi, [r15+H_NEWL]
    call order_tie
    jz 6f
51:
    inc rdi
    jmp 5b
6:
    mov eax, edi
    shl rax, 5
    lea rax, [r15+rax+COLD]
    lea r11, [r15+COLD]
    xor ecx, ecx
    xor edx, edx
7:
    cmp rax, r11
    je 8f
    sub rax, 32
    test dword ptr [rax+META], M_OPEN
    jnz 7b
    mov ecx, [rax+WC]
    mov edx, [rax+WDX]
8:
    ret
endfn place_new

fn open_insert
    push rbx
    push rax
.Loi_next:
    mov ecx, [r15+H_MINCUR]
    cmp [r15+rcx+MY], r13
    jne .Loi_done
    lea eax, [rcx+32]
    mov [r15+H_MINCUR], eax
    lea rsi, [r15+rcx]
    mov r8, [rsi+MX]
    mov r9, r13
    mov eax, [rsi+MVF]
    mov edx, eax
    and edx, V_CLIP
    mov r10d, eax
    and r10d, V_OPEN
    shl r10d, 3
    or edx, r10d
    mov [r15+H_TYPE], edx
    test eax, V_START+V_END
    jnz .Loi_single
    and eax, -16
    vmovdqu xmm0, [r15+rax]
    mov edx, [rsi+MVB]
    vmovdqu xmm1, [r15+rdx-16]
    vmovdqu xmm2, [r15+rax+16]
    vpsubq xmm3, xmm1, xmm0
    vpsubq xmm4, xmm2, xmm0
    vcvtqq2pd xmm3, xmm3
    vcvtqq2pd xmm4, xmm4
    vunpckhpd xmm5, xmm3, xmm3
    vunpckhpd xmm6, xmm4, xmm4
    vdivsd xmm3, xmm3, xmm5
    vdivsd xmm4, xmm4, xmm6
    mov r10, [r15+rdx-8]
    mov r11, [r15+rax+24]
    cmp r10, r13
    jne 1f
    vmovsd xmm3, [rip+c_dblmax]
    cmp [r15+rdx-16], r8
    jle 1f
    vxorpd xmm5, xmm5, xmm5
    vsubsd xmm3, xmm5, xmm3
1:
    sub edx, 16
    add eax, 16
    mov edi, [rsi+MMB]
    mov ebx, [rsi+MMF]
    mov esi, -16
    vucomisd xmm4, xmm3
    jbe 2f
    xchg eax, edx
    xchg edi, ebx
    xchg r10, r11
    vmovapd xmm5, xmm3
    vmovapd xmm3, xmm4
    vmovapd xmm4, xmm5
    neg esi
2:
    mov [r15+H_NEWL+VTOP], edx
    mov [r15+H_NEWL+EID], ecx
    mov [r15+H_NEWL+DIR], esi
    mov [r15+H_NEWR+VTOP], eax
    or ecx, 1
    mov [r15+H_NEWR+EID], ecx
    neg esi
    mov [r15+H_NEWR+DIR], esi
    sar esi, 4
    mov [r15+H_NEWR+WDX], esi
    neg esi
    mov [r15+H_NEWL+WDX], esi
    mov ecx, [r15+H_TYPE]
    mov eax, ebx
    and eax, 1
    shl eax, 5
    or eax, ecx
    mov [r15+H_NEWR+META], eax
    and ebx, -16
    mov [r15+H_NEWR+VMAX], ebx
    mov eax, edi
    and eax, 1
    shl eax, 5
    lea eax, [rax+rcx+M_LEFT]
    mov [r15+H_NEWL+META], eax
    and edi, -16
    mov [r15+H_NEWL+VMAX], edi
    vmovq xmm10, r10
    vpinsrq xmm10, xmm10, r11, 1
    vunpcklpd xmm11, xmm3, xmm4
    call place_new
    test dword ptr [r15+H_TYPE], V_CLIP
    jz 40f
    mov esi, [r15+H_NEWL+WDX]
    test edx, edx
    jz 32f
    mov eax, ecx
    imul eax, edx
    test eax, eax
    jns 31f
    lea eax, [rcx+1]
    cmp eax, 2
    jbe 32f
31:
    xor edx, esi
    lea eax, [rcx+rsi]
    test edx, edx
    cmovns ecx, eax
    jmp 33f
32:
    mov ecx, esi
33:
    mov [r15+H_NEWL+WC], ecx
    mov [r15+H_NEWR+WC], ecx
    xor ebx, ebx
    jmp 50f
40:
    call inside_clip
    mov ebx, eax
50:
    movsxd rcx, dword ptr [r15+H_NEWL+DIR]
    mov edx, [r15+H_NEWL+VTOP]
    mov eax, [r15+H_NEWR+VTOP]
    add rdx, rcx
    sub rax, rcx
    vmovq xmm12, [r15+rdx+8]
    vmovhps xmm12, xmm12, [r15+rax+8]
    add rdx, rcx
    sub rax, rcx
    vmovq xmm13, [r15+rdx+8]
    vmovhps xmm13, xmm13, [r15+rax+8]
    vmovq xmm14, r8
    vpunpcklqdq xmm14, xmm14, xmm14
    vmovq xmm15, r9
    vpunpcklqdq xmm15, xmm15, xmm15
    call insert_pair
    vmovdqu ymm0, [r15+H_NEWL]
    vmovdqu ymm1, [r15+H_NEWR]
    vmovdqu [r15+rax+COLD], ymm0
    vmovdqu [r15+rax+COLD+32], ymm1
    test ebx, ebx
    jz 20f
    call start_open_pair
20:
    mov rbx, rdi
    inc rdi
21:
    lea rax, [rdi+1]
    cmp rax, r14
    jae 25f
    cmp r8, [r15+rdi*8+CXC+8]
    jl 25f
    jg 22f
    mov esi, edi
    shl rsi, 5
    lea rsi, [r15+rsi+COLD]
    inc rdi
    call order_tie
    lea rdi, [rdi-1]
    jz 25f
22:
    call cross_open
    inc rdi
    jmp 21b
25:
    mov r10, [r15+rdi*8+TYC]
    cmp r10, r9
    je 26f
    cmp rbp, r10
    cmovl rbp, r10
    jmp 27f
26:
    call push_horz
27:
    mov rdi, rbx
28:
    mov r10, [r15+rdi*8+TYC]
    cmp r10, r9
    je 29f
    cmp rbp, r10
    cmovl rbp, r10
    jmp .Loi_next
29:
    call push_horz
    jmp .Loi_next
.Loi_single:
    mov edx, eax
    and edx, -16
    test eax, V_END
    mov r10d, 16
    mov r11d, -16
    cmovnz r10d, r11d
    mov ebx, [rsi+MMF]
    cmovnz ebx, [rsi+MMB]
    movsxd r10, r10d
    mov [r15+H_NEWL+DIR], r10d
    lea r11, [rdx+r10]
    mov [r15+H_NEWL+VTOP], r11d
    mov [r15+H_NEWL+EID], ecx
    mov eax, r10d
    sar eax, 4
    mov [r15+H_NEWL+WDX], eax
    mov eax, ebx
    and eax, 1
    shl eax, 5
    or eax, M_OPEN+M_LEFT
    mov [r15+H_NEWL+META], eax
    and ebx, -16
    mov [r15+H_NEWL+VMAX], ebx
    mov rax, [r15+r11+8]
    vmovq xmm10, rax
    vmovdqu xmm0, [r15+rdx]
    vmovdqu xmm1, [r15+r11]
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm11, xmm2, xmm3
    cmp rax, r13
    jne 1f
    vmovsd xmm11, [rip+c_dblmax]
    cmp [r15+r11], r8
    jle 1f
    vxorpd xmm5, xmm5, xmm5
    vsubsd xmm11, xmm5, xmm11
1:
    vmovq xmm12, [r15+r11+24]
    vmovq xmm13, [r15+r11+40]
    test r10d, r10d
    jns 2f
    vmovq xmm12, [r15+r11-8]
    vmovq xmm13, [r15+r11-24]
2:
    vmovq xmm14, r8
    vmovq xmm15, r9
    call place_new
    call inside_clip
    mov ebx, eax
    call open1
    mov eax, edi
    shl rax, 5
    vmovdqu ymm0, [r15+H_NEWL]
    vmovdqu [r15+rax+COLD], ymm0
    test ebx, ebx
    jz 28b
    call start_open
    jmp 28b
.Loi_done:
    cmp rbp, [r15+rcx+MY]
    cmovl rbp, [r15+rcx+MY]
    pop rax
    pop rbx
    ret
endfn open_insert

fn inside_clip
    test edx, edx
    jz 1f
    mov eax, ecx
    imul eax, edx
    add edx, ecx
    test eax, eax
    cmovs ecx, edx
1:
    xor eax, eax
    test ecx, ecx
    setnz al
    mov ecx, [r15+H_OP]
    and ecx, 1
    xor eax, ecx
    ret
endfn inside_clip

fn horizontal_open
    push rbx
    mov rbx, rdi
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VMAX]
    xor edx, edx
    cmp [r15+rax+8], r13
    cmovne eax, edx
    mov [r15+H_VM], eax
    call heading
    cmp dword ptr [r15+rbx*4+OREC], 0
    je .Lho_outer
    mov rdi, rbx
    mov r8, [r15+rbx*8+CXC]
    mov r9, r13
    call add_op
.Lho_outer:
.Lho_inner:
    mov rsi, rbx
    cmp dword ptr [r15+H_LTR], 0
    je 1f
    inc rsi
    cmp rsi, r14
    jae .Lho_end
    jmp 2f
1:
    dec rsi
    js .Lho_end
2:
    mov ecx, esi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r11d, [r15+H_VM]
    cmp eax, r11d
    je .Lho_pair
    mov edx, ebx
    shl rdx, 5
    cmp r11d, [r15+rdx+COLD+VTOP]
    jne 21f
    test dword ptr [r15+rdx+COLD+META], M_OEND
    jz .Lho_cross
21:
    mov rax, [r15+rsi*8+CXC]
    cmp dword ptr [r15+H_LTR], 0
    je 3f
    cmp rax, [r15+H_HR]
    jg .Lho_end
    jmp 4f
3:
    cmp rax, [r15+H_HL]
    jl .Lho_end
4:
    mov r11d, [r15+rdx+COLD+VTOP]
    cmp rax, [r15+r11]
    jne .Lho_cross
    mov r10, [r15+rsi*8+TYC]
    cmp r10, [r15+rsi*8+BYC]
    je .Lho_cross
    mov ecx, [r15+rcx+COLD+META]
    test dword ptr [r15+rdx+COLD+META], M_OPEN
    movsxd rdx, dword ptr [r15+rdx+COLD+DIR]
    lea r11, [r11+rdx]
    mov r10, [r15+r11+8]
    mov edx, 0
    jnz 45f
    test ecx, M_OPEN
    jz 45f
    cmp dword ptr [r15+rsi*4+OREC], 0
    sete dl
45:
    call top_x_at
    cmp dword ptr [r15+H_LTR], 0
    je 5f
    sub rax, rdx
    cmp rax, [r15+r11]
    jge .Lho_end
    jmp .Lho_cross
5:
    add rax, rdx
    cmp rax, [r15+r11]
    jle .Lho_end
.Lho_cross:
    mov r8, [r15+rsi*8+CXC]
    mov r9, r13
    mov [r15+H_T0], r8
    cmp dword ptr [r15+H_LTR], 0
    je 6f
    mov rdi, rbx
    call cross_open
    inc rbx
    jmp 7f
6:
    mov rdi, rsi
    call cross_open
    dec rbx
7:
    mov rax, [r15+H_T0]
    mov [r15+rbx*8+CXC], rax
    jmp .Lho_inner
.Lho_pair:
    mov [r15+H_PAIR], rsi
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 12f
9:
    mov ecx, ebx
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov rdi, rbx
    cmp eax, [r15+H_VM]
    je 11f
    call add_op
    call advance_open
    jmp 9b
11:
    mov rsi, [r15+H_PAIR]
    cmp rdi, rsi
    cmova rdi, rsi
    call add_max_open
12:
    mov rdi, rbx
    mov rsi, [r15+H_PAIR]
    cmp rdi, rsi
    cmova rdi, rsi
    call erase2
    pop rbx
    ret
.Lho_end:
    mov rdi, rbx
    mov ecx, ebx
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    cmp eax, [r15+rcx+COLD+VMAX]
    jne 14f
    test dword ptr [r15+rcx+COLD+META], M_OEND
    jnz .Lho_open_end
14:
    movsxd rdx, dword ptr [r15+rcx+COLD+DIR]
    add rdx, rax
    mov rdx, [r15+rdx+8]
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 13f
    mov [r15+H_T1], rdx
    call add_op
    mov rdx, [r15+H_T1]
13:
    mov rdi, rbx
    cmp rdx, r13
    jne 15f
    call advance_open
    mov rdi, rbx
    call heading
    jmp .Lho_outer
15:
    call advance_open
    pop rbx
    ret
.Lho_open_end:
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 16f
    call add_op
16:
    mov rdi, rbx
    call erase1
    pop rbx
    ret
endfn horizontal_open

fn horizontals_open
    mov ecx, [r15+H_STACKN]
    test ecx, ecx
    jz 9f
    dec ecx
    mov [r15+H_STACKN], ecx
    mov eax, [r15+rcx*4+STACK]
    lea rcx, [r15+COLD+EID]
    xor edi, edi
1:
    cmp rdi, r14
    jae horizontals_open
    cmp [rcx], eax
    je 2f
    add rcx, 32
    inc rdi
    jmp 1b
2:
    call horizontal_open
    jmp horizontals_open
9:
    ret
endfn horizontals_open

fn intersect_open
    push rbx
    push rax
    call build_nodes
    lea rbx, [r15+NODES]
.Lio_node:
    mov eax, [r15+H_NODEEND]
    add rax, r15
    cmp rbx, rax
    jae .Lio_done
    next_node
    call cross_open
    add rbx, 32
    jmp .Lio_node
.Lio_done:
    pop rax
    pop rbx
    ret
endfn intersect_open

fn tops_open
    push rbx
    push rax
    mov rbx, rdi
.Lto_next:
    vpbroadcastq zmm16, r13
    mov rax, rbx
    and rax, -8
    mov ecx, ebx
    and ecx, 7
    mov edx, 255
    shl edx, cl
    and edx, 255
1:
    cmp rax, r14
    jae .Lto_done
    vpcmpeqq k1, zmm16, [r15+rax*8+TYC]
    kmovb ecx, k1
    and ecx, edx
    jnz 2f
    mov edx, 255
    add rax, 8
    jmp 1b
2:
    tzcnt ecx, ecx
    lea rbx, [rax+rcx]
    cmp rbx, r14
    jae .Lto_done
    mov ecx, ebx
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov [r15+rbx*8+CXC], r8
    mov rdi, rbx
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Lto_max
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 3f
    call add_op
3:
    call advance_open
    mov rdi, rbx
    inc rbx
    cmp [r15+rdi*8+TYC], r13
    jne .Lto_next
    call push_horz
    jmp .Lto_next
.Lto_max:
    test dword ptr [r15+rcx+COLD+META], M_OEND
    jnz .Lto_end
    lea rsi, [rbx+1]
4:
    cmp rsi, r14
    jae 5f
    add rcx, 32
    cmp [r15+rcx+COLD+VTOP], eax
    je 6f
    inc rsi
    jmp 4b
5:
    inc rbx
    jmp .Lto_next
6:
    mov [r15+H_PAIR], rsi
9:
    lea rax, [rdi+1]
    cmp rax, [r15+H_PAIR]
    jae 10f
    call cross_open
    inc rdi
    jmp 9b
10:
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 11f
    call add_max_open
11:
    call erase2
    jmp .Lto_next
.Lto_end:
    cmp dword ptr [r15+rbx*4+OREC], 0
    je 12f
    call add_op
12:
    call erase1
    jmp .Lto_next
.Lto_done:
    pop rax
    pop rbx
    ret
endfn tops_open

.macro open_events lazy
.Lop\lazy\()_events:
    test rbx, rbx
    jz .Lop\lazy\()_group_done
.Lop\lazy\()_event:
    tzcnt rdi, rbx
    mov rax, [r15+H_GROUP]
    shl rax, 6
    sub rax, [r15+H_SHIFT]
    add rdi, rax
    mov ecx, edi
    shl rcx, 5
    mov eax, [r15+rcx+COLD+VTOP]
    cmp eax, [r15+rcx+COLD+VMAX]
    je .Lop\lazy\()_max
    movsxd r9, dword ptr [r15+rcx+COLD+DIR]
    lea rdx, [rax+r9]
    lea r11, [rdx+r9*2]
    vmovdqu xmm0, [r15+rax]
    vmovdqu xmm1, [r15+rdx]
    mov r8, [r15+rax]
    mov [r15+rcx+COLD+VTOP], edx
    vpsubq xmm2, xmm1, xmm0
    vcvtqq2pd xmm2, xmm2
    vunpckhpd xmm3, xmm2, xmm2
    vdivsd xmm3, xmm2, xmm3
    mov rdx, [r15+rdx+8]
    mov r10d, edi
    and r10d, 7
    mov eax, 1
    shlx eax, eax, r10d
    kmovb k5, eax
    mov r10, rdi
    and r10, -8
    vmovdqa64 zmm8, [r15+r10*8+TYC]
    vmovdqa64 zmm9, [r15+r10*8+N1C]
    vmovdqa64 zmm4, [r15+r10*8+N2C]
    vmovdqa64 zmm8{k5}, zmm9
    vmovdqa64 zmm9{k5}, zmm4
    vpbroadcastq zmm4{k5}, [r15+r11+8]
    vmovdqa64 zmm5, [r15+r10*8+BXC]
    vmovdqa64 zmm6, [r15+r10*8+BYC]
    vmovdqa64 zmm7, [r15+r10*8+DXC]
    vpbroadcastq zmm5{k5}, xmm0
    vmovdqa64 zmm6{k5}, zmm16
    vbroadcastsd zmm7{k5}, xmm3
    vmovdqa64 [r15+r10*8+TYC], zmm8
    vmovdqa64 [r15+r10*8+N1C], zmm9
    vmovdqa64 [r15+r10*8+N2C], zmm4
    vmovdqa64 [r15+r10*8+BXC], zmm5
    vmovdqa64 [r15+r10*8+BYC], zmm6
    vmovdqa64 [r15+r10*8+DXC], zmm7
    mov esi, [r15+rdi*4+OREC]
    blsr rbx, rbx
    test esi, esi
    jz .Lop\lazy\()_cold
    append_op
.Lop\lazy\()_cold:
    cmp rdx, r13
    je .Lop\lazy\()_flat
    cmp rbp, rdx
    cmovl rbp, rdx
.if \lazy
    neighbour_bounds
.endif
.Lop\lazy\()_after:
    test rbx, rbx
    jnz .Lop\lazy\()_event
.Lop\lazy\()_group_done:
    mov rax, [r15+H_GROUP]
    inc rax
    cmp rax, [r15+H_GROUPS]
    jae .Lop\lazy\()_next
    mov [r15+H_GROUP], rax
    mov rbx, [r15+rax*8+H_SPOT]
    jmp .Lop\lazy\()_events
.Lop\lazy\()_flat:
    mov eax, edi
    shl rax, 5
    test dword ptr [r15+rax+COLD+META], M_OPEN
    jnz 1f
    call trim
    jmp 2f
1:
    mov eax, [r15+rax+COLD+VTOP]
    mov rcx, [r15+rax]
    mov rax, [rip+c_dblmax]
    mov rdx, rax
    btc rdx, 63
    cmp rcx, r8
    cmovg rax, rdx
    mov [r15+rdi*8+DXC], rax
2:
    call push_horz
.if \lazy
    call fill_x
.endif
    inc rdi
    jmp .Los_tops_from
.Lop\lazy\()_max:
    mov r8, [r15+rax]
    mov r9, r13
    test dword ptr [r15+rcx+COLD+META], M_OEND
    jnz .Lop\lazy\()_end
    lea rdx, [rdi+1]
    cmp rdx, r14
    jae .Lop\lazy\()_slow
    cmp [r15+rcx+COLD+32+VTOP], eax
    jne .Lop\lazy\()_slow
    blsr rdx, rbx
    jz .Lop\lazy\()_slow
    mov rbx, rdx
    blsr rbx, rbx
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 1f
    call add_max_open
1:
    call erase2
    add qword ptr [r15+H_SHIFT], 2
.if \lazy
    call pair_bound
.endif
    jmp .Lop\lazy\()_after
.Lop\lazy\()_end:
    blsr rbx, rbx
    cmp dword ptr [r15+rdi*4+OREC], 0
    je 1f
    call add_op
1:
    call erase1
    inc qword ptr [r15+H_SHIFT]
.if \lazy
    call pair_bound
.endif
    jmp .Lop\lazy\()_after
.Lop\lazy\()_slow:
.if \lazy
    call fill_x
.endif
    jmp .Los_tops_from
.endm

fn open_sweep
    push rax
    begin_sweep
    cmp r13, rbp
    je .Los_done
.Los_outer:
    call open_insert
    cmp dword ptr [r15+H_STACKN], 0
    je .Los_dispatch
    call horizontals_open
.Los_dispatch:
    mov [r15+H_BOTY], r13
    mov rax, 0x8000000000000000
    cmp rbp, rax
    je .Los_done
    test r14, r14
    jz .Los_empty
    mov r13, rbp
.p2align 5
.Lop0_beam:
    beam_positions
    kortestb k4, k4
    jnz .Los_unsorted
    cmp r14, 24
    jbe .Lop0_events
    dec dword ptr [r15+H_COOL]
    jns .Lop0_events
    call wide_bounds
    vcvtsi2sd xmm0, xmm15, rbp
    vucomisd xmm0, xmm20
    ja .Los_lazy
    mov eax, [r15+H_WAIT]
    mov [r15+H_COOL], eax
    lea ecx, [rax+rax]
    mov edx, 64
    cmp ecx, edx
    cmova ecx, edx
    mov [r15+H_WAIT], ecx
    open_events 0
.Lop0_next:
    mov eax, [r15+H_MINCUR]
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Los_outer
    cmp rbp, rcx
    cmovl rbp, rcx
    mov [r15+H_BOTY], r13
    test r14, r14
    jz .Los_dispatch
    mov r13, rbp
    jmp .Lop0_beam
.Los_unsorted:
    find_descents
    call intersect_open
    jmp .Lop0_beam
.Los_tops_from:
    call tops_open
    cmp dword ptr [r15+H_STACKN], 0
    je 1f
    call horizontals_open
    jmp .Los_outer
1:
    mov eax, [r15+H_MINCUR]
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Los_outer
    cmp rbp, rcx
    cmovl rbp, rcx
    jmp .Los_dispatch
.Los_empty:
    mov r13, rbp
    mov rbp, 0x8000000000000000
    jmp .Los_outer
.Los_done:
    mov dword ptr [r15+H_CLEAN], 1
    pop rax
    ret
.Los_lazy:
    mov dword ptr [r15+H_RUN], 0
    jmp .Lop1_events
.p2align 5
.Lop1_beam:
    beam_tops
    open_events 1
.Lop1_next:
    mov eax, [r15+H_MINCUR]
    mov rcx, [r15+rax+MY]
    cmp rcx, r13
    je .Los_lazy_minimum
    cmp rbp, rcx
    cmovl rbp, rcx
    mov [r15+H_BOTY], r13
    cmp r14, 8
    jbe .Los_dispatch
    mov r13, rbp
    inc dword ptr [r15+H_RUN]
    vcvtsi2sd xmm0, xmm15, rbp
    vucomisd xmm0, xmm20
    ja .Lop1_beam
    cmp dword ptr [r15+H_RUN], 3
    jb 1f
    mov dword ptr [r15+H_WAIT], 4
    jmp .Lop0_beam
1:
    mov eax, [r15+H_WAIT]
    mov [r15+H_COOL], eax
    lea ecx, [rax+rax]
    mov edx, 64
    cmp ecx, edx
    cmova ecx, edx
    mov [r15+H_WAIT], ecx
    jmp .Lop0_beam
.Los_lazy_minimum:
    call fill_x
    jmp .Los_outer
endfn open_sweep

fn build_open
    push rbx
    mov ebx, RECS+16
    mov rdi, [r15+H_OUTPEND]
    mov r11, [r15+H_OUTCEND]
    mov esi, OPREV
    cmp dword ptr [r15+H_REV], 0
    jne 1f
    mov esi, ONEXT
1:
    add rsi, r15
2:
    cmp ebx, [r15+H_RECEND]
    jae 9f
    mov eax, [r15+rbx+RPTS]
    add ebx, 16
    test eax, eax
    jz 2b
    mov ecx, [r15+rax+ONEXT]
    cmp ecx, eax
    je 2b
    cmp dword ptr [r15+H_REV], 0
    cmove eax, ecx
    mov rdx, rdi
    mov r8, [r15+rax]
    mov r9, [r15+rax+8]
    mov [rdi], r8
    mov [rdi+8], r9
    add rdi, 16
    mov ecx, [rsi+rax]
3:
    cmp ecx, eax
    je 4f
    xor r8, [r15+rcx]
    xor r9, [r15+rcx+8]
    vmovdqu xmm0, [r15+rcx]
    vmovdqu [rdi], xmm0
    or r8, r9
    lea r10, [rdi+16]
    cmovnz rdi, r10
    mov r8, [r15+rcx]
    mov r9, [r15+rcx+8]
    mov ecx, [rsi+rcx]
    jmp 3b
4:
    mov rcx, rdi
    sub rcx, rdx
    shr rcx, 4
    mov [r11], ecx
    add r11, 4
    mov rax, rdi
    sub rax, r15
    capacity rax, OUTP+16*MAXN-64
    jmp 2b
9:
    mov [r15+H_OUTPEND], rdi
    mov [r15+H_OUTCEND], r11
    call count_output
    pop rbx
    ret
endfn build_open

.globl asmclip_box
fn asmclip_box
    mov rax, 0x7fffffffffffffff
    vpbroadcastq zmm0, rax
    vpternlogq zmm1, zmm0, zmm0, 0x55
    shl rsi, 4
    add rsi, rdi
    lea rcx, [rsi-64]
    cmp rsi, rdi
    je 3f
    cmp rdi, rcx
    ja 2f
.p2align 4
1:
    vmovdqu64 zmm2, [rdi]
    vpminsq zmm0, zmm0, zmm2
    vpmaxsq zmm1, zmm1, zmm2
    add rdi, 64
    cmp rdi, rcx
    jbe 1b
2:
    sub rsi, rdi
    jbe 3f
    shr esi, 3
    mov eax, -1
    bzhi eax, eax, esi
    kmovb k1, eax
    vpminsq zmm0{k1}, zmm0, [rdi]
    vpmaxsq zmm1{k1}, zmm1, [rdi]
3:
    vextracti64x4 ymm2, zmm0, 1
    vextracti64x4 ymm3, zmm1, 1
    vpminsq ymm0, ymm0, ymm2
    vpmaxsq ymm1, ymm1, ymm3
    vextracti128 xmm2, ymm0, 1
    vextracti128 xmm3, ymm1, 1
    vpminsq xmm0, xmm0, xmm2
    vpmaxsq xmm1, xmm1, xmm3
    vmovdqu [rdx], xmm0
    vmovdqu [rdx+16], xmm1
    vzeroupper
    ret
endfn asmclip_box

.globl asmclip_begin
fn asmclip_begin
    push r15
    mov r15, rdi
    call init_load
    pop r15
    ret
endfn asmclip_begin

.globl asmclip_add
fn asmclip_add
    enter_ctx
    mov [r15+H_TYPE], ecx
    mov rdi, rsi
    mov rsi, rdx
    cmp ecx, 2
    je 1f
    call load_views
    jmp finish_ok
1:
    call load_open_views
    jmp finish_ok
endfn asmclip_add

.globl asmclip_run
fn asmclip_run
    enter_ctx
    call init_run
    mov rsi, [r15+H_REQ]
    mov eax, [rsi+REQ_OP]
    mov [r15+H_OP], eax
    mov eax, [rsi+REQ_REV]
    mov [r15+H_REV], eax
    mov eax, [rsi+REQ_PRES]
    mov [r15+H_PRES], eax
    mov eax, [rsi+REQ_FILL]
    call set_fill
    mov eax, [rsi+REQ_OPEN]
    mov [r15+H_OPEN], eax
    test eax, eax
    jz .Lof_union
    call open_sweep
    call build_open
    mov [r15+H_OPSEND], r12d
    jmp finish_ok
endfn asmclip_run

.set PATHS, FLATX+64
.set NORMS, OPS+64
.set EDGE2, OPS+32*MAXN/2+64

.macro away dst, tmp
    vpandq \tmp, \dst, zmm31
    vporq \tmp, \tmp, zmm30
    vaddpd \dst, \dst, \tmp
    vcvttpd2qq \dst, \dst
.endm

.macro away1 dst, tmp
    vandpd \tmp, \dst, xmm31
    vorpd \tmp, \tmp, xmm30
    vaddpd \dst, \dst, \tmp
    vcvttpd2qq \dst, \dst
.endm

fn path_area
    vxorpd xmm0, xmm0, xmm0
    cmp rdx, 48
    jb 9f
    lea r8, [rdi+rdx-16]
    mov r9, rdi
    lea r10, [rdi+rdx]
    test edx, 16
    jz 1f
    mov r10, r8
1:
    cmp r9, r10
    jae 2f
    shoelace_term xmm1, [r8+8], [r9+8], [r8], [r9]
    vaddsd xmm0, xmm0, xmm1
    lea r8, [r9+16]
    shoelace_term xmm1, [r9+8], [r8+8], [r9], [r8]
    vaddsd xmm0, xmm0, xmm1
    add r9, 32
    jmp 1b
2:
    test edx, 16
    jz 3f
    shoelace_term xmm1, [r8+8], [r9+8], [r8], [r9]
    vaddsd xmm0, xmm0, xmm1
3:
    vmulsd xmm0, xmm0, [rip+c_half]
9:
    ret
endfn path_area

fn strip_path
    lea rax, [rdx+8]
    shl rax, 4
    add rax, rdi
    sub rax, r15
    capacity rax, FLATX+16*MAXN
    shl rdx, 4
    add rdx, rsi
    mov rcx, rdi
    cmp rsi, rdx
    jae 3f
    vmovdqu xmm0, [rsi]
    vmovdqu [rcx], xmm0
    add rcx, 16
    add rsi, 16
    mov r8d, 0x55
    kmovb k3, r8d
    lea r9, [rdx-64]
    cmp rsi, r9
    ja 11f
.p2align 5
1:
    vmovdqu64 zmm0, [rsi]
    vpcmpneqq k1, zmm0, [rsi-16]
    kmovb eax, k1
    add rsi, 64
    mov r10d, eax
    shr r10d, 1
    or eax, r10d
    and eax, r8d
    lea eax, [rax+rax*2]
    kmovb k2, eax
    popcnt eax, eax
    vpcompressq zmm0{k2}{z}, zmm0
    vmovdqu64 [rcx], zmm0
    lea rcx, [rcx+rax*8]
    cmp rsi, r9
    jbe 1b
11:
    mov r10, rdx
    sub r10, rsi
    jz 2f
    shr r10d, 3
    mov eax, -1
    bzhi r10d, eax, r10d
    kmovb k4, r10d
    vmovdqu64 zmm0{k4}{z}, [rsi]
    vpcmpneqq k1{k4}, zmm0, [rsi-16]
    kmovb eax, k1
    mov r10d, eax
    shr r10d, 1
    or eax, r10d
    and eax, r8d
    lea eax, [rax+rax*2]
    kmovb k2, eax
    popcnt eax, eax
    vpcompressq zmm0{k2}{z}, zmm0
    vmovdqu64 [rcx], zmm0
    lea rcx, [rcx+rax*8]
2:
    lea r8, [rcx-16]
    cmp r8, rdi
    jbe 3f
    mov r9, [r8]
    mov r10, [r8+8]
    xor r9, [rdi]
    xor r10, [rdi+8]
    or r9, r10
    jnz 3f
    mov rcx, r8
    jmp 2b
3:
    mov rdx, rcx
    sub rdx, rdi
    ret
endfn strip_path

fn build_normals
    mov rax, 0x8000000000000000
    vpbroadcastq zmm7, rax
    vbroadcastsd zmm8, [rip+c_one]
    xor ecx, ecx
    lea r8, [r15+NORMS]
    lea r9, [r15+EDGE2]
.p2align 5
1:
    vmovdqu64 zmm0, [rdi+rcx+16]
    vmovdqu64 zmm1, [rdi+rcx+80]
    vpsubq zmm0, zmm0, [rdi+rcx]
    vpsubq zmm1, zmm1, [rdi+rcx+64]
    vcvtqq2pd zmm0, zmm0
    vcvtqq2pd zmm1, zmm1
    vunpcklpd zmm2, zmm0, zmm1
    vunpckhpd zmm3, zmm0, zmm1
    vmulpd zmm4, zmm2, zmm2
    vmulpd zmm5, zmm3, zmm3
    vaddpd zmm4, zmm4, zmm5
    vsqrtpd zmm5, zmm4
    vdivpd zmm5, zmm8, zmm5
    vmulpd zmm2, zmm2, zmm5
    vmulpd zmm3, zmm3, zmm5
    vpxorq zmm2, zmm2, zmm7
    vunpcklpd zmm0, zmm3, zmm2
    vunpckhpd zmm1, zmm3, zmm2
    vmovupd [r8+rcx], zmm0
    vmovupd [r8+rcx+64], zmm1
    vunpcklpd zmm2, zmm4, zmm4
    vunpckhpd zmm3, zmm4, zmm4
    vmovupd [r9+rcx], zmm2
    vmovupd [r9+rcx+64], zmm3
    sub rcx, -128
    cmp rcx, rdx
    jb 1b
    vmovupd xmm0, [r8+rdx-16]
    vmovupd [r8-16], xmm0
    vmovupd xmm0, [r9+rdx-16]
    vmovupd [r9-16], xmm0
    ret
endfn build_normals

fn square_corner
    vmovupd xmm0, [r8+rax-16]
    vmovupd xmm1, [r8+rax]
    vsubpd xmm2, xmm1, xmm0
    vpermilpd xmm2, xmm2, 1
    vxorpd xmm3, xmm3, xmm3
    vmovq xmm4, [rip+c_signbit]
    vunpcklpd xmm4, xmm3, xmm4
    vxorpd xmm2, xmm2, xmm4
    vmulpd xmm3, xmm2, xmm2
    vhaddpd xmm3, xmm3, xmm3
    vsqrtsd xmm3, xmm3, xmm3
    vucomisd xmm3, [rip+c_tiny]
    jae 1f
    vxorpd xmm2, xmm2, xmm2
    jmp 2f
1:
    vmovsd xmm5, [rip+c_one]
    vdivsd xmm3, xmm5, xmm3
    vmovddup xmm3, xmm3
    vmulpd xmm2, xmm2, xmm3
2:
    vmovddup xmm15, [r15+H_DXL]
    vandpd xmm3, xmm15, [rip+c_absmask]
    vcvtqq2pd xmm5, [rdi+rax]
    vcvtqq2pd xmm6, [rdi+rax-16]
    vmulpd xmm3, xmm3, xmm2
    vaddpd xmm3, xmm3, xmm5
    vpermilpd xmm2, xmm2, 1
    vxorpd xmm2, xmm2, xmm4
    vmulpd xmm2, xmm2, xmm15
    vaddpd xmm7, xmm3, xmm2
    vsubpd xmm8, xmm3, xmm2
    vmulpd xmm0, xmm0, xmm15
    vaddpd xmm9, xmm6, xmm0
    vaddpd xmm10, xmm5, xmm0
    vsubpd xmm11, xmm8, xmm7
    vsubpd xmm12, xmm10, xmm9
    vpermilpd xmm13, xmm11, 1
    vmulpd xmm13, xmm13, xmm12
    vhsubpd xmm13, xmm13, xmm13
    vmovapd xmm0, xmm3
    vxorpd xmm1, xmm1, xmm1
    vucomisd xmm13, xmm1
    je 3f
    vsubpd xmm14, xmm7, xmm9
    vpermilpd xmm12, xmm12, 1
    vmulpd xmm14, xmm14, xmm12
    vhsubpd xmm14, xmm14, xmm14
    vdivsd xmm14, xmm14, xmm13
    vmovapd xmm0, xmm7
    vucomisd xmm1, xmm14
    jae 3f
    vmovapd xmm0, xmm8
    vucomisd xmm14, [rip+c_one]
    jae 3f
    vmovddup xmm14, xmm14
    vmulpd xmm14, xmm14, xmm11
    vaddpd xmm0, xmm7, xmm14
3:
    vsubpd xmm1, xmm3, xmm0
    vaddpd xmm1, xmm3, xmm1
    away1 xmm0, xmm2
    away1 xmm1, xmm2
    vmovdqu [r11], xmm0
    vmovdqu [r11+16], xmm1
    add r11, 32
    ret
endfn square_corner

fn offset_path
    push rbx
    push rdx
    vmovdqu xmm0, [rdi+rdx-16]
    vmovdqu [rdi-16], xmm0
    vmovdqu xmm0, [rdi]
    vmovdqu [rdi+rdx], xmm0
    call build_normals
    mov rsi, [r15+H_REQ]
    mov rax, 0x8000000000000000
    vpbroadcastq zmm31, rax
    vbroadcastsd zmm30, [rip+c_belowhalf]
    vbroadcastsd zmm29, [r15+H_DXL]
    vbroadcastsd zmm28, [rip+c_one]
    vbroadcastsd zmm27, [rip+c_spike]
    vbroadcastsd zmm26, [rip+c_flat]
    vbroadcastsd zmm25, [r15+H_DXR]
    vbroadcastsd zmm24, [rip+c_four]
    vpxorq zmm23, zmm23, zmm23
    lea r11, [r15+OUTP]
    xor ecx, ecx
    mov r10d, 0x55
.p2align 5
1:
    mov rax, r11
    sub rax, r15
    capacity rax, OUTP+16*MAXN-1024
    vmovupd zmm0, [r8+rcx-16]
    vmovupd zmm1, [r8+rcx+48]
    vmovupd zmm2, [r8+rcx]
    vmovupd zmm3, [r8+rcx+64]
    vunpcklpd zmm4, zmm0, zmm1
    vunpckhpd zmm5, zmm0, zmm1
    vunpcklpd zmm6, zmm2, zmm3
    vunpckhpd zmm7, zmm2, zmm3
    vmulpd zmm8, zmm7, zmm4
    vmulpd zmm9, zmm5, zmm6
    vsubpd zmm8, zmm8, zmm9
    vmulpd zmm9, zmm6, zmm4
    vmulpd zmm10, zmm7, zmm5
    vaddpd zmm9, zmm9, zmm10
    vaddpd zmm10, zmm28, zmm9
    vmulpd zmm11, zmm29, zmm8
    vpandnq zmm12, zmm31, zmm11
    vdivpd zmm12, zmm12, zmm10
    vmulpd zmm13, zmm24, zmm12
    vmulpd zmm12, zmm13, zmm12
    vmovupd zmm13, [r9+rcx-16]
    vunpcklpd zmm13, zmm13, [r9+rcx+48]
    vmovupd zmm14, [r9+rcx]
    vunpcklpd zmm14, zmm14, [r9+rcx+64]
    vcmppd k1, zmm9, zmm27, 14
    vcmppd k2{k1}, zmm11, zmm23, 1
    vcmppd k3{k2}, zmm12, zmm13, 2
    vcmppd k3{k3}, zmm12, zmm14, 2
    vcmppd k4, zmm9, zmm26, 14
    vcmppd k5, zmm9, zmm25, 14
    korb k4, k4, k5
    kandnb k4, k2, k4
    korb k4, k4, k3
    vdivpd zmm15, zmm29, zmm10
    vcvtqq2pd zmm16, [rdi+rcx]
    vcvtqq2pd zmm17, [rdi+rcx+64]
    vaddpd zmm4, zmm4, zmm6
    vaddpd zmm5, zmm5, zmm7
    vmulpd zmm4, zmm4, zmm15
    vmulpd zmm5, zmm5, zmm15
    vunpcklpd zmm6, zmm4, zmm5
    vunpckhpd zmm7, zmm4, zmm5
    vaddpd zmm16, zmm16, zmm6
    vaddpd zmm17, zmm17, zmm7
    away zmm16, zmm6
    away zmm17, zmm7
    mov rax, rdx
    sub rax, rcx
    kmovb ebx, k4
    cmp rax, 128
    jb 2f
    cmp ebx, 255
    jne 2f
    vmovdqu64 [r11], zmm16
    vmovdqu64 [r11+64], zmm17
    sub r11, -128
    sub rcx, -128
    cmp rcx, rdx
    jb 1b
    jmp 8f
2:
    vmovdqu64 [r15+H_SPOT], zmm16
    vmovdqu64 [r15+H_SPOT+64], zmm17
    kmovb eax, k2
    pext r12d, eax, r10d
    shr eax, 1
    pext eax, eax, r10d
    shl eax, 4
    or r12d, eax
    pext eax, ebx, r10d
    shr ebx, 1
    pext ebx, ebx, r10d
    shl ebx, 4
    or ebx, eax
    lea r13, [rcx+128]
    cmp r13, rdx
    cmova r13, rdx
    mov rax, rcx
    lea r14, [r15+H_SPOT]
    sub r14, rcx
3:
    test ebx, 1
    jz 4f
    vmovdqu xmm0, [r14+rax]
    vmovdqu [r11], xmm0
    add r11, 16
    jmp 6f
4:
    test r12d, 1
    jz 5f
    vcvtqq2pd xmm0, [rdi+rax]
    vmulpd xmm1, xmm29, [r8+rax-16]
    vmulpd xmm2, xmm29, [r8+rax]
    vaddpd xmm1, xmm1, xmm0
    vaddpd xmm2, xmm2, xmm0
    away1 xmm1, xmm3
    away1 xmm2, xmm3
    vmovdqu xmm0, [rdi+rax]
    vmovdqu [r11], xmm1
    vmovdqu [r11+16], xmm0
    vmovdqu [r11+32], xmm2
    add r11, 48
    jmp 6f
5:
    call square_corner
6:
    shr ebx, 1
    shr r12d, 1
    add rax, 16
    cmp rax, r13
    jb 3b
    mov rcx, r13
    cmp rcx, rdx
    jb 1b
8:
    lea rsi, [r15+OUTP]
    mov rdx, r11
    sub rdx, rsi
    shr rdx, 4
    call load_path
    pop rdx
    pop rbx
    ret
endfn offset_path

.globl asmclip_offset
fn asmclip_offset
    enter_ctx
    call init_job
    mov rsi, [r15+H_REQ]
    mov dword ptr [r15+H_TYPE], 0
    mov dword ptr [r15+H_OP], 0
    mov eax, [rsi+REQ_PRES]
    mov [r15+H_PRES], eax
    mov rax, [rsi+REQ_SUBJ]
    mov [r15+H_T0], rax
    mov rax, [rsi+REQ_NSUBJ]
    mov [r15+H_T1], rax
    lea rdi, [r15+PATHS]
    lea r13, [r15+OUTC]
    mov rbx, 0x7fffffffffffffff
    mov rbp, rbx
    inc rbp
    xor r12d, r12d
    xor r14d, r14d
.Lof_scan:
    cmp qword ptr [r15+H_T1], 0
    je .Lof_scanned
    mov rax, [r15+H_T0]
    mov rsi, [rax]
    mov rdx, [rax+8]
    add qword ptr [r15+H_T0], 16
    dec qword ptr [r15+H_T1]
    call strip_path
    mov [r13], edx
    add r13, 4
    mov rax, r13
    sub rax, r15
    capacity rax, OUTC+4*MAXR
    xor r8d, r8d
    xor r11d, r11d
    vmovq xmm1, rbx
    vpinsrq xmm1, xmm1, rbp, 1
    vshufi64x2 zmm1, zmm1, zmm1, 0
.p2align 4
11:
    lea rax, [r8+64]
    cmp rax, rdx
    ja 1f
    vmovdqu64 zmm0, [rdi+r8]
    vpcmpgtq k1, zmm0, zmm1
    vpcmpeqq k2, zmm0, zmm1
    vpcmpgtq k3, zmm1, zmm0
    kmovb eax, k1
    kmovb ecx, k2
    kmovb esi, k3
    and ecx, 0xAA
    add esi, esi
    and ecx, esi
    or eax, ecx
    test eax, 0xAA
    jnz 1f
    add r8, 64
    jmp 11b
1:
    cmp r8, rdx
    jae 5f
    mov rax, [rdi+r8+8]
    cmp rax, rbp
    jl 4f
    jg 2f
    cmp [rdi+r8], rbx
    jge 4f
2:
    test r11d, r11d
    jnz 3f
    push r8
    call path_area
    pop r8
    vxorpd xmm1, xmm1, xmm1
    vucomisd xmm0, xmm1
    je 5f
    xor r12d, r12d
    vucomisd xmm1, xmm0
    seta r12b
    mov r11d, 1
    mov r14d, 1
3:
    mov rbx, [rdi+r8]
    mov rbp, [rdi+r8+8]
    vbroadcasti64x2 zmm1, [rdi+r8]
4:
    add r8, 16
    test r8d, 48
    jz 11b
    jmp 1b
5:
    lea rdi, [rdi+rdx+32]
    jmp .Lof_scan
.Lof_scanned:
    mov rsi, [r15+H_REQ]
    vmovsd xmm0, [rsi+REQ_DELTA]
    vandpd xmm1, xmm0, [rip+c_absmask]
    vucomisd xmm1, [rip+c_half]
    setb byte ptr [r15+H_T2]
    test r14d, r14d
    jnz 1f
    vmovapd xmm0, xmm1
1:
    test r12d, r12d
    jz 2f
    vxorpd xmm0, xmm0, [rip+c_signbit16]
2:
    vmovsd [r15+H_DXL], xmm0
    vmovsd xmm1, [rsi+REQ_MITER]
    vmovsd xmm2, [rip+c_two]
    vucomisd xmm1, [rip+c_one]
    jbe 3f
    vmulsd xmm1, xmm1, xmm1
    vdivsd xmm2, xmm2, xmm1
3:
    vsubsd xmm2, xmm2, [rip+c_one]
    vmovsd [r15+H_DXR], xmm2
    mov eax, [rsi+REQ_REV]
    xor eax, r12d
    mov [r15+H_REV], eax
    lea eax, [r12+2]
    call set_fill
    mov [r15+H_T0], r13
    lea rax, [r15+OUTC]
    mov [r15+H_T1], rax
    lea rdi, [r15+PATHS]
.Lof_path:
    mov rax, [r15+H_T1]
    cmp rax, [r15+H_T0]
    jae .Lof_union
    mov edx, [rax]
    add rax, 4
    mov [r15+H_T1], rax
    mov [r15+H_T3], rdi
    mov [r15+H_TYL], rdx
    cmp byte ptr [r15+H_T2], 0
    jne .Lof_copy
    test edx, edx
    jz .Lof_next
    cmp edx, 16
    je .Lof_point
    call offset_path
.Lof_next:
    mov rdi, [r15+H_T3]
    mov rdx, [r15+H_TYL]
    lea rdi, [rdi+rdx+32]
    jmp .Lof_path
.Lof_copy:
    mov rsi, rdi
    shr rdx, 4
    call load_path
    jmp .Lof_next
.Lof_point:
    vmovsd xmm0, [r15+H_DXL]
    vucomisd xmm0, [rip+c_one]
    jb .Lof_next
    vroundsd xmm0, xmm0, xmm0, 2
    vcvttsd2si rax, xmm0
    mov r8, [rdi]
    mov r9, [rdi+8]
    lea rsi, [r15+OUTP]
    mov rcx, r8
    mov rdx, r9
    sub rcx, rax
    sub rdx, rax
    add r8, rax
    add r9, rax
    mov [rsi], rcx
    mov [rsi+8], rdx
    mov [rsi+16], r8
    mov [rsi+24], rdx
    mov [rsi+32], r8
    mov [rsi+40], r9
    mov [rsi+48], rcx
    mov [rsi+56], r9
    mov edx, 4
    call load_path
    jmp .Lof_next
.Lof_union:
    call sweep
    cmp dword ptr [r15+H_TREE], 0
    je 1f
    call clear_extras
1:
    call process_joins
    call build_paths
    mov [r15+H_OPSEND], r12d
    jmp finish_ok
endfn asmclip_offset

.section .note.GNU-stack,"",@progbits
#endif
