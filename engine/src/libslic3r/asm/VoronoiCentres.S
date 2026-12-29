#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.altmacro

.section .rodata
.p2align 6
.Ldigit:
    .quad 0xfffffffffffff
.Ltop:
    .quad 0x8000000000000
.Lword:
    .quad 0xffffffff
.Lsign:
    .quad 0x8000000000000000
.Lone:
    .double 1.0
.Lshift32:
    .double 4294967296.0
.L1:
    .quad 1
.L31:
    .quad 31
.L32:
    .quad 32
.L52:
    .quad 52
.L64:
    .quad 64
.L104:
    .quad 104
.Lbias:
    .quad 991

.text

.macro LOAD_B r, o, from
    vmovdqa64 zmm\r,[\from+64*\o]
.endm
.macro CLEAR r
    vpxorq zmm\r,zmm\r,zmm\r
.endm
.macro MADD low, high, a, b
    vpmadd52luq zmm\low,zmm\a,zmm\b
    vpmadd52huq zmm\high,zmm\a,zmm\b
.endm
.macro TWICE r
    vpaddq zmm\r,zmm\r,zmm\r
.endm
.macro LESS_B r, b
    vpsubq zmm\r{k1},zmm\r,zmm\b
.endm
.macro LESS_A r, o, from
    vpsubq zmm\r{k2},zmm\r,[\from+64*\o]
.endm
.macro CARRY r, next
    vpsraq zmm20,zmm\r,52
    vpandq zmm\r,zmm\r,zmm31
    vpaddq zmm\next,zmm\next,zmm20
    vmovdqa64 [rdi+64*\r],zmm\r
.endm
.macro LAST r
    vpandq zmm\r,zmm\r,zmm31
    vmovdqa64 [rdi+64*\r],zmm\r
.endm

.macro COLUMNS_CLEAR count
    .set i,0
    .rept \count
    CLEAR %i
    .set i,i+1
    .endr
.endm
.macro COLUMNS_STORE nout
    .set i,0
    .rept \nout-1
    CARRY %i, %(i+1)
    .set i,i+1
    .endr
    LAST %i
.endm

.macro PRODUCT na, nb, nout, a, b, signed_a, signed_b
    .set i,0
    .rept \nb
    LOAD_B %(21+i), %i, \b
    .set i,i+1
    .endr
    .set i,0
    .rept \na
    LOAD_B 20, %i, \a
    .set j,0
    .rept \nb
    MADD %(i+j), %(i+j+1), 20, %(21+j)
    .set j,j+1
    .endr
    .set i,i+1
    .endr
    .if \signed_a
    vptestmq k1,zmm20,[rip+.Ltop]{1to8}
    .set j,0
    .rept \nb
    .if \na+j<\nout
    LESS_B %(\na+j), %(21+j)
    .endif
    .set j,j+1
    .endr
    .endif
    .if \signed_b
    TOP_B %(20+\nb)
    .set i,0
    .rept \na
    .if \nb+i<\nout
    LESS_A %(\nb+i), %i, \a
    .endif
    .set i,i+1
    .endr
    .endif
.endm
.macro TOP_B r
    vptestmq k2,zmm\r,[rip+.Ltop]{1to8}
.endm

.macro TIMES_BODY na, nb, nout, signed_a, signed_b
.p2align 5
.Ltimes_\na\()_\nb\()_\nout\():
    COLUMNS_CLEAR \na+\nb
    PRODUCT \na, \nb, \nout, rsi, rdx, \signed_a, \signed_b
    COLUMNS_STORE \nout
    ret
.endm

.macro ADDEND_PLUS r
    vpaddq zmm\r,zmm\r,[r8+64*\r]
.endm
.macro ADDEND_MINUS r
    vpsubq zmm\r,zmm\r,[r8+64*\r]
.endm

.macro TIMES_PLUS_BODY na, nb, nout
.p2align 5
.Ltimes_plus_\na\()_\nb\()_\nout\():
    COLUMNS_CLEAR \na+\nb
    PRODUCT \na, \nb, \nout, rsi, rdx, 1, 1
    .set i,0
    .rept \nout
    ADDEND_PLUS %i
    .set i,i+1
    .endr
    COLUMNS_STORE \nout
    ret
.endm

.macro TWICE_LESS_BODY n, nout, less
.p2align 5
.Ltwice_\n\()_\nout\()_\less\():
    COLUMNS_CLEAR 2*\n
    PRODUCT \n, \n, \nout, rsi, rdx, 1, 1
    .set i,0
    .rept \nout
    TWICE %i
    .if \less
    ADDEND_MINUS %i
    .endif
    .set i,i+1
    .endr
    COLUMNS_STORE \nout
    ret
.endm

.macro SUM_BODY na, nb, nc, nd, nout, signed
.p2align 5
.Lsum_\na\()_\nb\()_\nc\()_\nd\()_\nout\():
    COLUMNS_CLEAR \nout+1
    PRODUCT \na, \nb, \nout, rsi, rdx, \signed, 1
    PRODUCT \nc, \nd, \nout, r8, r9, 1, 1
    COLUMNS_STORE \nout
    ret
.endm

.macro SQUARES n, from
    .set i,0
    .rept \n
    LOAD_B %(21+i), %i, \from
    .set i,i+1
    .endr
    .set i,0
    .rept \n
    .set j,i+1
    .rept \n-i-1
    MADD %(i+j), %(i+j+1), %(21+i), %(21+j)
    .set j,j+1
    .endr
    .set i,i+1
    .endr
    TOP_A %(20+\n)
    .set i,0
    .rept \n
    LESS_SQUARE %(\n+i), %(21+i)
    .set i,i+1
    .endr
    .set i,0
    .rept 2*\n
    TWICE %i
    .set i,i+1
    .endr
    .set i,0
    .rept \n
    MADD %(2*i), %(2*i+1), %(21+i), %(21+i)
    .set i,i+1
    .endr
.endm
.macro TOP_A r
    vptestmq k1,zmm\r,[rip+.Ltop]{1to8}
.endm
.macro LESS_SQUARE r, a
    .if \r<limit
    vpsubq zmm\r{k1},zmm\r,zmm\a
    .endif
.endm

.macro SQUARE_BODY n, nout
.p2align 5
.Lsquare_\n\()_\nout\():
    .set limit,\nout
    COLUMNS_CLEAR 2*\n
    SQUARES \n, rsi
    COLUMNS_STORE \nout
    ret
.endm

TIMES_BODY 3, 2, 4, 0, 0
TIMES_BODY 4, 2, 5, 0, 0
TIMES_BODY 5, 2, 6, 0, 0
TIMES_BODY 9, 2, 10, 0, 0
TIMES_BODY 5, 3, 8, 0, 0
TIMES_BODY 8, 3, 10, 0, 0
TIMES_BODY 10, 3, 12, 0, 0
TIMES_BODY 17, 3, 20, 0, 0
TIMES_BODY 5, 4, 9, 1, 0
TIMES_BODY 2, 2, 3, 0, 0
.macro SIGNED_SCALE_BODY na, nout
.p2align 5
.Lsigned_scale_\na\()_\nout\():
    COLUMNS_CLEAR \na+2
    PRODUCT \na, 2, \nout, rsi, rdx, 1, 1
    COLUMNS_STORE \nout
    ret
.endm
SIGNED_SCALE_BODY 5, 6
SIGNED_SCALE_BODY 9, 10
TIMES_PLUS_BODY 2, 1, 2
TWICE_LESS_BODY 2, 3, 0
TWICE_LESS_BODY 2, 4, 0
TWICE_LESS_BODY 3, 5, 0
TWICE_LESS_BODY 3, 5, 1
TWICE_LESS_BODY 5, 9, 1
SUM_BODY 2, 1, 2, 1, 2, 1
SUM_BODY 2, 1, 2, 1, 3, 1
SUM_BODY 4, 1, 3, 2, 5, 0
SQUARE_BODY 2, 3
SQUARE_BODY 2, 4
SQUARE_BODY 3, 5
SQUARE_BODY 4, 8
SQUARE_BODY 5, 9
SQUARE_BODY 5, 10
SQUARE_BODY 6, 12
SQUARE_BODY 9, 17
SQUARE_BODY 10, 20

.p2align 5
.Lsquares_2_4:
    .set limit,4
    COLUMNS_CLEAR 4
    SQUARES 2, rsi
    vmovdqa64 zmm8,zmm0
    vmovdqa64 zmm9,zmm1
    vmovdqa64 zmm10,zmm2
    vmovdqa64 zmm11,zmm3
    COLUMNS_CLEAR 4
    SQUARES 2, rdx
    vpaddq zmm0,zmm0,zmm8
    vpaddq zmm1,zmm1,zmm9
    vpaddq zmm2,zmm2,zmm10
    vpaddq zmm3,zmm3,zmm11
    COLUMNS_STORE 4
    ret

.p2align 5
.Ldifference:
    vpxorq zmm4,zmm4,zmm4
    xor eax,eax
.p2align 4
.Ldifference_digit:
    vmovdqa64 zmm0,[rsi+rax]
    vpsubq zmm0,zmm0,[rdx+rax]
    vpaddq zmm0,zmm0,zmm4
    vpsraq zmm4,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi+rax],zmm0
    add rax,64
    dec ecx
    jnz .Ldifference_digit
    ret

.p2align 5
.Lsum_less:
    vpxorq zmm4,zmm4,zmm4
    xor eax,eax
.p2align 4
.Lsum_less_digit:
    vmovdqa64 zmm0,[rsi+rax]
    vpaddq zmm0,zmm0,[rdx+rax]
    vpsubq zmm0,zmm0,[r8+rax]
    vpaddq zmm0,zmm0,zmm4
    vpsraq zmm4,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi+rax],zmm0
    add rax,64
    dec ecx
    jnz .Lsum_less_digit
    ret

.p2align 5
.Lvalue:
    mov eax,ecx
    shl eax,6
    lea rax,[rsi+rax-64]
    vmovdqa64 zmm5,[rsi]
    vmovdqa64 zmm0,[rax]
    vptestmq k6,zmm0,[rip+.Ltop]{1to8}
    vpmovm2q zmm7,k6
    vpandq zmm24,zmm7,zmm31
    vpbroadcastq zmm25{k6}{z},[rip+.L1]
    vptestnmq k1{k6},zmm5,zmm5
    kortestb k1,k1
    jnz .Lvalue_settle
.Lvalue_ready:
    kxnorb k7,k7,k7
    vpxorq zmm1,zmm1,zmm1
    vpxorq zmm2,zmm2,zmm2
    vpxorq zmm3,zmm3,zmm3
    vpbroadcastq zmm4,[rip+.L52]
    dec ecx
    cmp ecx,2
    jb .Lvalue_low
    imul r8d,ecx,52
.p2align 4
.Lvalue_scan:
    vpxorq zmm5,zmm24,[rax]
    vptestmq k1{k7},zmm5,zmm5
    kortestb k1,k1
    jz .Lvalue_skip
    vmovdqa64 zmm1{k1},zmm5
    vpxorq zmm2{k1},zmm24,[rax-64]
    vpxorq zmm5,zmm24,[rax-128]
    cmp ecx,2
    jne .Lvalue_inner
    vpaddq zmm5,zmm5,zmm25
.Lvalue_inner:
    vmovdqa64 zmm3{k1},zmm5
    vpbroadcastq zmm4{k1},r8
    kandnb k7,k1,k7
    kortestb k7,k7
    jz .Lvalue_found
.Lvalue_skip:
    sub rax,64
    sub r8d,52
    dec ecx
    cmp ecx,2
    jae .Lvalue_scan
.Lvalue_low:
    vpxorq zmm1{k7},zmm24,[rsi+64]
    vpxorq zmm5,zmm24,[rsi]
    vpaddq zmm2{k7},zmm5,zmm25
.Lvalue_found:
    vpsllq zmm5,zmm1,52
    vporq zmm5,zmm5,zmm2
    vplzcntq zmm6,zmm1
    vpaddq zmm8,zmm4,[rip+.L64]{1to8}
    vpsubq zmm8,zmm8,zmm6
    vpcmpuq k2,zmm8,[rip+.L64]{1to8},2
    vcvtuqq2pd zmm0,zmm5
    kortestb k2,k2
    jc .Lvalue_sign
    vpaddq zmm8,zmm8,[rip+.L31]{1to8}
    vpsrlq zmm8,zmm8,5
    vpsllq zmm8,zmm8,5
    vpsubq zmm8,zmm8,[rip+.L64]{1to8}
    vpsubq zmm9,zmm8,zmm4
    vpxorq zmm10,zmm10,zmm10
    vpsubq zmm11,zmm10,zmm9
    vpsllvq zmm12,zmm1,zmm11
    vpsrlvq zmm13,zmm1,zmm9
    vpaddq zmm14,zmm9,[rip+.L52]{1to8}
    vpsubq zmm15,zmm10,zmm14
    vpsrlvq zmm16,zmm2,zmm14
    vpsllvq zmm17,zmm2,zmm15
    vpaddq zmm18,zmm9,[rip+.L104]{1to8}
    vpsrlvq zmm19,zmm3,zmm18
    vpternlogq zmm12,zmm13,zmm16,0xfe
    vpternlogq zmm12,zmm17,zmm19,0xfe
    vpaddq zmm11,zmm11,[rip+.L32]{1to8}
    vpsllvq zmm13,zmm1,zmm11
    vpsubq zmm14,zmm14,[rip+.L32]{1to8}
    vpaddq zmm15,zmm15,[rip+.L32]{1to8}
    vpsubq zmm18,zmm18,[rip+.L32]{1to8}
    vpsrlvq zmm16,zmm2,zmm14
    vpsllvq zmm17,zmm2,zmm15
    vpsrlvq zmm19,zmm3,zmm18
    vpternlogq zmm13,zmm16,zmm17,0xfe
    vporq zmm13,zmm13,zmm19
    vpandq zmm13,zmm13,[rip+.Lword]{1to8}
    vcvtuqq2pd zmm12,zmm12
    vcvtuqq2pd zmm13,zmm13
    vmulpd zmm12,zmm12,[rip+.Lshift32]{1to8}
    vaddpd zmm12,zmm12,zmm13
    vpaddq zmm8,zmm8,[rip+.Lbias]{1to8}
    vpsllq zmm8,zmm8,52
    vmulpd zmm12,zmm12,zmm8
    vblendmpd zmm0{k2},zmm12,zmm0
.Lvalue_sign:
    vpandq zmm7,zmm7,[rip+.Lsign]{1to8}
    vporq zmm0,zmm0,zmm7
    ret
.Lvalue_settle:
    vmovdqa64 zmm4,zmm25
    xor r9d,r9d
    mov r10d,ecx
.Lvalue_settle_digit:
    vpxorq zmm0,zmm24,[rsi+r9]
    vpaddq zmm0,zmm0,zmm4
    vpsrlq zmm4,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [r11+r9],zmm0
    add r9,64
    dec r10d
    jnz .Lvalue_settle_digit
    mov rsi,r11
    lea rax,[r11+r9-64]
    vpxorq zmm24,zmm24,zmm24
    vpxorq zmm25,zmm25,zmm25
    jmp .Lvalue_ready

.set at,0
.macro SLOT name, digits
    .set F_\name,at
    .set at,at+64*\digits
.endm

SLOT a0, 1
SLOT b0, 1
SLOT a1, 1
SLOT b1, 1
SLOT a2, 1
SLOT b2, 1
SLOT na0, 1
SLOT nb0, 1
SLOT na1, 1
SLOT nb1, 1
SLOT na2, 1
SLOT nb2, 1
SLOT npx, 1
SLOT npy, 1
SLOT o, 2
SLOT c0, 2
SLOT c1, 2
SLOT c2, 2
SLOT A, 2
SLOT B, 2
SLOT C, 2
SLOT m, 2
SLOT ix, 2
SLOT iy, 2
SLOT dx, 2
SLOT dy, 2
SLOT n0, 3
SLOT n1, 3
SLOT p0, 3
SLOT p1, 3
SLOT last, 5
SLOT distance, 4
SLOT AB, 3
SLOT P, 5
SLOT Q, 5
SLOT square, 9
SLOT first, 10
SLOT second, 10
SLOT W, 10
SLOT F, 9
SLOT t1, 20
SLOT t2, 20
SLOT t3, 20
SLOT t4, 20
SLOT scratch, 20
SLOT r1, 1
SLOT r2, 1
SLOT rl, 1
SLOT pr, 1
SLOT turn, 1
SLOT nested, 1
SLOT one, 1
SLOT negative, 1
SLOT left, 1
SLOT right, 1
SLOT va, 1
SLOT vb, 1
SLOT wa, 1
SLOT wb, 1
SLOT ws, 1
SLOT den, 1
.set FRAME,at

.macro CALL2 fn, out, x, y
    lea rdi,[rsp+F_\out]
    lea rsi,[rsp+F_\x]
    lea rdx,[rsp+F_\y]
    call .L\fn
.endm
.macro CALL3 fn, out, x, y, z
    lea r8,[rsp+F_\z]
    CALL2 \fn, \out, \x, \y
.endm
.macro CALL4 fn, out, x, y, z, w
    lea r9,[rsp+F_\w]
    CALL3 \fn, \out, \x, \y, \z
.endm
.macro DIFFERENCE n, out, x, y
    mov ecx,\n
    CALL2 difference, \out, \x, \y
.endm
.macro SUM_LESS n, out, x, y, z
    mov ecx,\n
    CALL3 sum_less, \out, \x, \y, \z
.endm
.macro VALUE n, x
    lea rsi,[rsp+F_\x]
    mov ecx,\n
    call .Lvalue
.endm
.macro ONE name, r
    vpandq zmm0,zmm\r,zmm31
    vmovdqa64 [rsp+F_\name],zmm0
.endm
.macro ONE_NEGATIVE name, r
    vpxorq zmm0,zmm0,zmm0
    vpsubq zmm0,zmm0,zmm\r
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rsp+F_\name],zmm0
.endm
.macro TWO name, r
    vpandq zmm0,zmm\r,zmm31
    vpsraq zmm1,zmm\r,52
    vpandq zmm1,zmm1,zmm31
    vmovdqa64 [rsp+F_\name],zmm0
    vmovdqa64 [rsp+F_\name+64],zmm1
.endm
.macro CROSS out, a, b, c, d
    vpmuldq zmm\out,zmm\a,zmm\d
    vpmuldq zmm0,zmm\b,zmm\c
    vpsubq zmm\out,zmm\out,zmm0
.endm
.macro DOT out, a, b, c, d
    vpmuldq zmm\out,zmm\a,zmm\c
    vpmuldq zmm0,zmm\b,zmm\d
    vpaddq zmm\out,zmm\out,zmm0
.endm
.macro ROOT name, r
    vcvtqq2pd zmm0,zmm\r
    vsqrtpd zmm0,zmm0
    vmovapd [rsp+F_\name],zmm0
.endm

.macro SAME out, a, b
    vpxorq zmm3,zmm3,zmm3
    vcmppd k4,zmm\a,zmm3,5
    vcmppd k4{k4},zmm\b,zmm3,5
    vcmppd k5,zmm\a,zmm3,10
    vcmppd k5{k5},zmm\b,zmm3,10
    korb k4,k4,k5
    kmovb \out,k4
.endm

.macro MERGE out, a, b, mask, label
    vmovapd zmm1,[rsp+F_\a]
    vsubpd zmm1,zmm1,[rsp+F_\b]
    vdivpd zmm0,zmm0,zmm1
    kmovb k1,\mask
    vmovapd zmm0{k1},[rsp+F_\out]
    vmovapd [rsp+F_\out],zmm0
\label:
.endm

.macro PAIR x, y, nin, squares, scales, nout
    LOCAL same
    VALUE \nin, \x
    vmulpd zmm0,zmm0,[rsp+F_r1]
    vmovapd [rsp+F_va],zmm0
    VALUE \nin, \y
    vmulpd zmm0,zmm0,[rsp+F_r2]
    vmovapd [rsp+F_vb],zmm0
    CALL2 \squares, t1, \x, \x
    CALL2 \scales, first, t1, A
    CALL2 \squares, t1, \y, \y
    CALL2 \scales, second, t1, B
    vmovapd zmm1,[rsp+F_va]
    vmovapd zmm2,[rsp+F_vb]
    vaddpd zmm0,zmm1,zmm2
    vmovapd [rsp+F_left],zmm0
    SAME r13d, 1, 2
    cmp r13d,255
    je same
    DIFFERENCE \nout, t1, first, second
    VALUE \nout, t1
    MERGE left, va, vb, r13d, same
.endm

.macro WHOLE nw, nf, ww, ff, fp, nr
    LOCAL same
    VALUE \nw, W
    vmovapd [rsp+F_wa],zmm0
    VALUE \nf, F
    vmulpd zmm0,zmm0,[rsp+F_pr]
    vmovapd [rsp+F_wb],zmm0
    vmovapd zmm1,[rsp+F_wa]
    vaddpd zmm2,zmm1,zmm0
    vmovapd [rsp+F_ws],zmm2
    vmovapd zmm2,zmm0
    SAME r13d, 1, 2
    cmp r13d,255
    je same
    CALL2 \ww, t1, W, W
    CALL2 \ff, t2, F, F
    CALL2 \fp, t3, t2, AB
    DIFFERENCE \nr, t4, t1, t3
    VALUE \nr, t4
    MERGE ws, wa, wb, r13d, same
    vmovapd zmm0,[rsp+F_ws]
.endm

.macro ENTER_KERNEL
    push rbp
    mov rbp,rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp,8
    and rsp,-64
    sub rsp,FRAME
    mov rbx,rdi
    lea r11,[rsp+F_scratch]
    vpbroadcastq zmm31,[rip+.Ldigit]
.endm
.macro LEAVE_KERNEL
    not r12d
    movzx eax,r12b
    vzeroupper
    lea rsp,[rbp-40]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
.endm

.macro NESTED_SUM f1, f0, whole, out
    LOCAL same
    CALL4 sum_4_1_3_2_5, P, distance, \f1, n1, \whole
    CALL4 sum_4_1_3_2_5, Q, distance, \f0, n0, \whole
    PAIR P, Q, 5, square_5_9, times_9_2_10, 10
    VALUE 2, \whole
    vptestmq k1,zmm0,zmm0
    vpxorq zmm0{k1},zmm0,[rsp+F_negative]
    vmulpd zmm0,zmm0,[rsp+F_rl]
    vmulpd zmm2,zmm0,[rsp+F_nested]
    vmovapd [rsp+F_right],zmm2
    vmovapd zmm1,[rsp+F_left]
    vaddpd zmm0,zmm1,zmm2
    vmovapd [rsp+F_va],zmm0
    SAME r14d, 1, 2
    cmp r14d,255
    je same
    CALL2 square_2_4, t1, \whole, \whole
    CALL2 times_5_4_9, square, last, t1
    CALL2 signed_scale_9_10, t2, square, m
    SUM_LESS 10, W, first, second, t2
    CALL3 twice_5_9_1, F, P, Q, square
    WHOLE 10, 9, square_10_20, square_9_17, times_17_3_20, 20
    MERGE va, left, right, r14d, same
    vmovapd zmm0,[rsp+F_va]
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+\out],zmm0
.endm

.globl pancake_centres_point_and_segments
.hidden pancake_centres_point_and_segments
.type pancake_centres_point_and_segments,@function
.p2align 5
pancake_centres_point_and_segments:
    ENTER_KERNEL
    vmovdqa64 zmm24,[rbx+4*64]
    vmovdqa64 zmm25,[rbx+5*64]
    vmovdqa64 zmm26,[rbx+8*64]
    vmovdqa64 zmm27,[rbx+9*64]
    vpsubq zmm20,zmm24,[rbx+2*64]
    vpsubq zmm21,zmm25,[rbx+3*64]
    vpsubq zmm22,zmm26,[rbx+6*64]
    vpsubq zmm23,zmm27,[rbx+7*64]
    vmovdqa64 zmm28,[rbx]
    vmovdqa64 zmm29,[rbx+64]
    ONE a0, 20
    ONE b0, 21
    ONE a1, 22
    ONE b1, 23
    ONE_NEGATIVE na0, 20
    ONE_NEGATIVE nb0, 21
    ONE_NEGATIVE na1, 22
    ONE_NEGATIVE nb1, 23
    ONE_NEGATIVE npx, 28
    ONE_NEGATIVE npy, 29
    CROSS 16, 22, 23, 20, 21
    TWO o, 16
    vcvtqq2pd zmm0,zmm16
    vmovapd [rsp+F_turn],zmm0
    vpsraq zmm0,zmm16,63
    vpxorq zmm0,zmm0,[rbx+10*64]
    vpandq zmm0,zmm0,[rip+.Lsign]{1to8}
    vmovdqa64 [rsp+F_negative],zmm0
    vporq zmm0,zmm0,[rip+.Lone]{1to8}
    vmovapd [rsp+F_one],zmm0
    CROSS 17, 21, 20, 25, 24
    TWO c0, 17
    CROSS 17, 22, 23, 26, 27
    TWO c1, 17
    DOT 18, 20, 21, 20, 21
    TWO A, 18
    ROOT r1, 18
    DOT 18, 22, 23, 22, 23
    TWO B, 18
    ROOT r2, 18
    DOT 19, 20, 21, 22, 23
    TWO m, 19
    vcvtqq2pd zmm0,zmm19
    vmovapd [rsp+F_vb],zmm0

    CALL4 sum_2_1_2_1_2, ix, c1, a0, c0, a1
    CALL4 sum_2_1_2_1_2, iy, c1, b0, c0, b1
    CALL3 times_plus_2_1_2, dx, o, npx, ix
    CALL3 times_plus_2_1_2, dy, o, npy, iy
    CALL4 sum_2_1_2_1_3, n0, dx, na0, dy, nb0
    CALL4 sum_2_1_2_1_3, n1, dx, na1, dy, nb1
    CALL4 sum_2_1_2_1_3, p0, dx, b0, dy, na0
    CALL4 sum_2_1_2_1_3, p1, dy, a1, dx, nb1
    CALL2 twice_3_5_0, last, p0, p1
    vmovdqa64 zmm0,[rsp+F_last+4*64]
    vptestmq k1,zmm0,[rip+.Ltop]{1to8}
    kmovb r12d,k1
    CALL2 squares_2_4, distance, dx, dy
    CALL2 times_2_2_3, AB, A, B

    VALUE 3, AB
    vsqrtpd zmm1,zmm0
    vmovapd [rsp+F_pr],zmm1
    vmovapd [rsp+F_va],zmm1
    vmovapd zmm2,[rsp+F_vb]
    vaddpd zmm0,zmm1,zmm2
    vmovapd [rsp+F_nested],zmm0
    SAME r13d, 1, 2
    cmp r13d,255
    je .Lmiddle
    CALL2 square_2_3, t1, m, m
    DIFFERENCE 3, t2, AB, t1
    VALUE 3, t2
    MERGE nested, va, vb, r13d, .Lmiddle
    vmovapd zmm0,[rsp+F_nested]
    vsqrtpd zmm0,zmm0
    vmovapd [rsp+F_nested],zmm0
    VALUE 5, last
    vsqrtpd zmm0,zmm0
    vmovapd [rsp+F_rl],zmm0

    PAIR n1, n0, 3, square_3_5, times_5_2_6, 6
    vmovapd zmm2,[rsp+F_one]
    vmulpd zmm2,zmm2,[rsp+F_rl]
    vmulpd zmm2,zmm2,[rsp+F_nested]
    vmovapd [rsp+F_right],zmm2
    vmovapd zmm1,[rsp+F_left]
    vaddpd zmm0,zmm1,zmm2
    vmovapd [rsp+F_den],zmm0
    SAME r14d, 1, 2
    cmp r14d,255
    je .Lscaled
    CALL2 signed_scale_5_6, t2, last, m
    SUM_LESS 6, W, first, second, t2
    CALL3 twice_3_5_1, F, n1, n0, last
    WHOLE 6, 5, square_6_12, square_5_10, times_10_3_12, 12
    MERGE den, left, right, r14d, .Lscaled
    vmovapd zmm0,[rsp+F_den]
    vmulpd zmm0,zmm0,[rsp+F_turn]
    vmovapd [rsp+F_den],zmm0
    vpxorq zmm1,zmm1,zmm1
    vcmppd k1,zmm0,zmm1,8
    kmovb eax,k1
    or r12d,eax

    NESTED_SUM a1, a0, ix, 11*64
    NESTED_SUM b1, b0, iy, 12*64
    LEAVE_KERNEL
.size pancake_centres_point_and_segments,.-pancake_centres_point_and_segments

.macro TRIPLE x, y, z, nin, squares, scales, nout, doubled, nf, ww, ff, fp, nr
    LOCAL same
    PAIR \x, \y, \nin, \squares, \scales, \nout
    VALUE \nin, \z
    vmulpd zmm2,zmm0,[rsp+F_rl]
    vmovapd [rsp+F_right],zmm2
    vmovapd zmm1,[rsp+F_left]
    vaddpd zmm0,zmm1,zmm2
    vmovapd [rsp+F_va],zmm0
    SAME r14d, 1, 2
    cmp r14d,255
    je same
    CALL2 \squares, t1, \z, \z
    CALL2 \scales, t2, t1, C
    SUM_LESS \nout, W, first, second, t2
    CALL2 \doubled, F, \x, \y
    WHOLE \nout, \nf, \ww, \ff, \fp, \nr
    MERGE va, left, right, r14d, same
    vmovapd zmm0,[rsp+F_va]
.endm

.macro CENTRE l0, l1, l2, n0, n1, n2, out
    CALL4 sum_2_1_2_1_2, ix, c2, \l1, c1, \n2
    CALL4 sum_2_1_2_1_2, iy, c0, \l2, c2, \n0
    CALL4 sum_2_1_2_1_2, dx, c1, \l0, c0, \n1
    TRIPLE ix, iy, dx, 2, square_2_4, times_4_2_5, 5, twice_2_4_0, 4, square_5_10, square_4_8, times_8_3_10, 10
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+\out],zmm0
.endm

.globl pancake_centres_segments
.hidden pancake_centres_segments
.type pancake_centres_segments,@function
.p2align 5
pancake_centres_segments:
    ENTER_KERNEL
    vmovdqa64 zmm20,[rbx+2*64]
    vmovdqa64 zmm21,[rbx+3*64]
    vmovdqa64 zmm22,[rbx+6*64]
    vmovdqa64 zmm23,[rbx+7*64]
    vmovdqa64 zmm24,[rbx+10*64]
    vmovdqa64 zmm25,[rbx+11*64]
    vmovdqa64 zmm26,[rbx]
    vmovdqa64 zmm27,[rbx+64]
    CROSS 16, 26, 27, 20, 21
    TWO c0, 16
    vpsubq zmm20,zmm20,zmm26
    vpsubq zmm21,zmm21,zmm27
    vmovdqa64 zmm26,[rbx+4*64]
    vmovdqa64 zmm27,[rbx+5*64]
    CROSS 16, 26, 27, 22, 23
    TWO c1, 16
    vpsubq zmm22,zmm22,zmm26
    vpsubq zmm23,zmm23,zmm27
    vmovdqa64 zmm26,[rbx+8*64]
    vmovdqa64 zmm27,[rbx+9*64]
    CROSS 16, 26, 27, 24, 25
    TWO c2, 16
    vpsubq zmm24,zmm24,zmm26
    vpsubq zmm25,zmm25,zmm27
    ONE a0, 20
    ONE b0, 21
    ONE a1, 22
    ONE b1, 23
    ONE a2, 24
    ONE b2, 25
    ONE_NEGATIVE na0, 20
    ONE_NEGATIVE nb0, 21
    ONE_NEGATIVE na1, 22
    ONE_NEGATIVE nb1, 23
    ONE_NEGATIVE na2, 24
    ONE_NEGATIVE nb2, 25
    DOT 18, 20, 21, 20, 21
    TWO A, 18
    ROOT r1, 18
    DOT 18, 22, 23, 22, 23
    TWO B, 18
    ROOT r2, 18
    DOT 18, 24, 25, 24, 25
    TWO C, 18
    ROOT rl, 18
    CROSS 16, 22, 23, 24, 25
    TWO ix, 16
    CROSS 16, 24, 25, 20, 21
    TWO iy, 16
    CROSS 16, 20, 21, 22, 23
    TWO dx, 16
    CALL2 times_2_2_3, AB, A, B
    VALUE 3, AB
    vsqrtpd zmm0,zmm0
    vmovapd [rsp+F_pr],zmm0
    TRIPLE ix, iy, dx, 2, square_2_3, times_3_2_4, 4, twice_2_3_0, 3, square_4_8, square_3_5, times_5_3_8, 8
    vmovapd [rsp+F_den],zmm0
    vpxorq zmm1,zmm1,zmm1
    vcmppd k1,zmm0,zmm1,8
    kmovb r12d,k1
    CENTRE a0, a1, a2, na0, na1, na2, 12*64
    CENTRE b0, b1, b2, nb0, nb1, nb2, 13*64
    LEAVE_KERNEL
.size pancake_centres_segments,.-pancake_centres_segments
.noaltmacro
.section .note.GNU-stack,"",@progbits
#endif
