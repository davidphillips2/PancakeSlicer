#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.altmacro

.section .rodata
.p2align 6
.Ldigit:        .quad 0xfffffffffffff
.Ltop:          .quad 0x8000000000000
.Lword:         .quad 0xffffffff
.Lsign:         .quad 0x8000000000000000
.Labs:          .quad 0x7fffffffffffffff
.Lshift32:      .double 4294967296.0
.Li1:           .quad 1
.Li31:          .quad 31
.Li32:          .quad 32
.Li52:          .quad 52
.Li64:          .quad 64
.Li104:         .quad 104
.Lbias:         .quad 991
.Lbias_low:     .quad 31
.Lscale_low:    .quad 0x03f0000000000000
.Lone:          .double 1.0
.Ltwo:          .double 2.0
.Lhalf:         .double 0.5
.Lquarter:      .double 0.25
.Leight:        .double 8.0
.Lulps:         .double 64.0
.text

.set ROW_FLIP, 12*64
.set ROW_X, 13*64
.set ROW_Y, 14*64
.set ROW_L, 15*64

.macro CLEAR_COLUMNS count
    .set i,0
    .rept \count
    ZERO %i
    .set i,i+1
    .endr
.endm
.macro ZERO r
    vpxorq zmm\r,zmm\r,zmm\r
.endm
.macro LOAD_DIGIT r, o, from
    vmovdqa64 zmm\r,[\from+64*\o]
.endm
.macro MADD low, high, a, b
    vpmadd52luq zmm\low,zmm\a,zmm\b
    vpmadd52huq zmm\high,zmm\a,zmm\b
.endm
.macro TEST_TOP k, r
    vptestmq \k,zmm\r,[rip+.Ltop]{1to8}
.endm
.macro TAKE_REG k, r, b
    vpsubq zmm\r{\k},zmm\r,zmm\b
.endm
.macro TAKE_MEM k, r, o, from
    vpsubq zmm\r{\k},zmm\r,[\from+64*\o]
.endm
.macro CARRY_OUT r, next
    vpsraq zmm20,zmm\r,52
    vpandq zmm\r,zmm\r,zmm31
    vpaddq zmm\next,zmm\next,zmm20
    vmovdqa64 [rdi+64*\r],zmm\r
.endm
.macro LAST_OUT r
    vpandq zmm\r,zmm\r,zmm31
    vmovdqa64 [rdi+64*\r],zmm\r
.endm
.macro STORE_COLUMNS nout
    .set i,0
    .rept \nout-1
    CARRY_OUT %i, %(i+1)
    .set i,i+1
    .endr
    LAST_OUT %i
.endm
.macro NEGATE_COLUMNS count
    vpxorq zmm20,zmm20,zmm20
    .set i,0
    .rept \count
    NEGATE_ONE %i
    .set i,i+1
    .endr
.endm
.macro NEGATE_ONE r
    vpsubq zmm\r,zmm20,zmm\r
.endm

.macro PRODUCT na, nb, nout, a, b
    .set i,0
    .rept \nb
    LOAD_DIGIT %(21+i), %i, \b
    .set i,i+1
    .endr
    .set i,0
    .rept \na
    LOAD_DIGIT 20, %i, \a
    .set j,0
    .rept \nb
    .if i+j<\nout
    MADD %(i+j), %(i+j+1), 20, %(21+j)
    .endif
    .set j,j+1
    .endr
    .set i,i+1
    .endr
    TEST_TOP k1, 20
    .set j,0
    .rept \nb
    .if \na+j<\nout
    TAKE_REG k1, %(\na+j), %(21+j)
    .endif
    .set j,j+1
    .endr
    TEST_TOP k2, %(20+\nb)
    .set i,0
    .rept \na
    .if \nb+i<\nout
    TAKE_MEM k2, %(\nb+i), %i, \a
    .endif
    .set i,i+1
    .endr
.endm

.macro FN_TIMES na, nb, nout
.p2align 5
.Ltimes_\na\()_\nb\()_\nout\():
    CLEAR_COLUMNS %(\na+\nb+1)
    PRODUCT \na, \nb, \nout, rsi, rdx
    STORE_COLUMNS \nout
    ret
.endm

.macro FN_PLUS na, nb, nc, nd, nout
.p2align 5
.Lplus_\na\()_\nb\()_\nc\()_\nd\()_\nout\():
    CLEAR_COLUMNS %(\nout+1)
    PRODUCT \nc, \nd, \nout, r8, r9
    PRODUCT \na, \nb, \nout, rsi, rdx
    STORE_COLUMNS \nout
    ret
.endm

.macro FN_MINUS na, nb, nc, nd, nout
.p2align 5
.Lminus_\na\()_\nb\()_\nc\()_\nd\()_\nout\():
    CLEAR_COLUMNS %(\nout+1)
    PRODUCT \nc, \nd, \nout, r8, r9
    NEGATE_COLUMNS \nout
    PRODUCT \na, \nb, \nout, rsi, rdx
    STORE_COLUMNS \nout
    ret
.endm

.macro DOUBLE_ONE r
    vpaddq zmm\r,zmm\r,zmm\r
.endm
.macro SQUARE_TAKE r, a
    .if \r<limit
    vpsubq zmm\r{k1},zmm\r,zmm\a
    .endif
.endm
.macro SQUARE_CORE n, from
    .set i,0
    .rept \n
    LOAD_DIGIT %(21+i), %i, \from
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
    TEST_TOP k1, %(20+\n)
    .set i,0
    .rept \n
    SQUARE_TAKE %(\n+i), %(21+i)
    .set i,i+1
    .endr
    .set i,0
    .rept 2*\n
    DOUBLE_ONE %i
    .set i,i+1
    .endr
    .set i,0
    .rept \n
    MADD %(2*i), %(2*i+1), %(21+i), %(21+i)
    .set i,i+1
    .endr
.endm
.macro FN_SQUARE n, nout
.p2align 5
.Lsquare_\n\()_\nout\():
    .set limit,\nout
    CLEAR_COLUMNS %(2*\n)
    SQUARE_CORE \n, rsi
    STORE_COLUMNS \nout
    ret
.endm

FN_TIMES 2, 2, 3
FN_TIMES 2, 2, 4
FN_TIMES 3, 1, 4
FN_TIMES 2, 1, 2
FN_TIMES 2, 1, 3
FN_TIMES 3, 2, 4
FN_TIMES 3, 2, 5
FN_TIMES 3, 3, 5
FN_TIMES 4, 1, 4
FN_TIMES 4, 2, 5
FN_TIMES 4, 3, 7
FN_TIMES 4, 2, 6
FN_TIMES 5, 2, 6
FN_TIMES 5, 2, 7
FN_TIMES 5, 3, 7
FN_TIMES 5, 3, 8
FN_TIMES 5, 4, 9
FN_TIMES 5, 5, 9
FN_TIMES 5, 5, 10
FN_TIMES 7, 2, 8
FN_TIMES 7, 3, 8
FN_TIMES 8, 2, 8
FN_TIMES 8, 3, 10
FN_TIMES 8, 4, 11
FN_TIMES 8, 8, 15
FN_TIMES 9, 2, 10
FN_TIMES 9, 9, 18
FN_TIMES 10, 9, 18
FN_TIMES 10, 2, 10
FN_TIMES 10, 3, 12
FN_TIMES 10, 5, 15
FN_TIMES 17, 3, 20
FN_TIMES 18, 2, 20
FN_PLUS 2, 1, 2, 1, 2
FN_PLUS 2, 1, 2, 1, 3
FN_PLUS 2, 2, 2, 2, 4
FN_PLUS 3, 1, 3, 1, 4
FN_PLUS 3, 2, 3, 2, 4
FN_PLUS 4, 1, 3, 2, 5
FN_MINUS 2, 1, 2, 1, 2
FN_MINUS 2, 1, 2, 1, 3
FN_SQUARE 1, 2
FN_SQUARE 2, 3
FN_SQUARE 2, 4
FN_SQUARE 3, 4
FN_SQUARE 3, 5
FN_SQUARE 4, 7
FN_SQUARE 4, 8
FN_SQUARE 5, 9
FN_SQUARE 5, 10
FN_SQUARE 6, 12
FN_SQUARE 8, 15
FN_SQUARE 9, 17
FN_SQUARE 9, 18
FN_SQUARE 10, 20

.p2align 5
.Ladd_digits:
    vpxorq zmm4,zmm4,zmm4
    xor eax,eax
.p2align 4
1:  vmovdqa64 zmm0,[rsi+rax]
    vpaddq zmm0,zmm0,[rdx+rax]
    vpaddq zmm0,zmm0,zmm4
    vpsraq zmm4,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi+rax],zmm0
    add rax,64
    dec ecx
    jnz 1b
    ret
.p2align 5
.Lsub_digits:
    vpxorq zmm4,zmm4,zmm4
    xor eax,eax
.p2align 4
1:  vmovdqa64 zmm0,[rsi+rax]
    vpsubq zmm0,zmm0,[rdx+rax]
    vpaddq zmm0,zmm0,zmm4
    vpsraq zmm4,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi+rax],zmm0
    add rax,64
    dec ecx
    jnz 1b
    ret

.p2align 5
.Lnegate_digits:
    vpxorq zmm4,zmm4,zmm4
    vpxorq zmm5,zmm5,zmm5
    xor eax,eax
.p2align 4
1:  vpsubq zmm0,zmm4,[rsi+rax]
    vpaddq zmm0,zmm0,zmm5
    vpsraq zmm5,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi+rax],zmm0
    add rax,64
    dec ecx
    jnz 1b
    ret

.p2align 5
.Lvalue:
    vpbroadcastq zmm26,[rip+.Lbias]
.Lvalue_biased:
    mov eax,ecx
    shl eax,6
    lea rax,[rsi+rax-64]
    vmovdqa64 zmm5,[rsi]
    vmovdqa64 zmm0,[rax]
    vptestmq k6,zmm0,[rip+.Ltop]{1to8}
    vpmovm2q zmm7,k6
    vpandq zmm24,zmm7,zmm31
    vpbroadcastq zmm25{k6}{z},[rip+.Li1]
    vptestnmq k1{k6},zmm5,zmm5
    kortestb k1,k1
    jnz .Lvalue_settle
.Lvalue_ready:
    kxnorb k7,k7,k7
    vpxorq zmm1,zmm1,zmm1
    vpxorq zmm2,zmm2,zmm2
    vpxorq zmm3,zmm3,zmm3
    vpbroadcastq zmm4,[rip+.Li52]
    dec ecx
    jz .Lvalue_single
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
.Lvalue_single:
    vpxorq zmm5,zmm24,[rsi]
    vpaddq zmm2{k7},zmm5,zmm25
.Lvalue_found:
    vpsllq zmm5,zmm1,52
    vporq zmm5,zmm5,zmm2
    vplzcntq zmm6,zmm1
    vpaddq zmm8,zmm4,[rip+.Li64]{1to8}
    vpsubq zmm8,zmm8,zmm6
    vpcmpuq k2,zmm8,[rip+.Li64]{1to8},2
    vcvtuqq2pd zmm0,zmm5
    kortestb k2,k2
    jc .Lvalue_sign
    vpaddq zmm8,zmm8,[rip+.Li31]{1to8}
    vpsrlq zmm8,zmm8,5
    vpsllq zmm8,zmm8,5
    vpsubq zmm8,zmm8,[rip+.Li64]{1to8}
    vpsubq zmm9,zmm8,zmm4
    vpxorq zmm10,zmm10,zmm10
    vpsubq zmm11,zmm10,zmm9
    vpsllvq zmm12,zmm1,zmm11
    vpsrlvq zmm13,zmm1,zmm9
    vpaddq zmm14,zmm9,[rip+.Li52]{1to8}
    vpsubq zmm15,zmm10,zmm14
    vpsrlvq zmm16,zmm2,zmm14
    vpsllvq zmm17,zmm2,zmm15
    vpaddq zmm18,zmm9,[rip+.Li104]{1to8}
    vpsrlvq zmm19,zmm3,zmm18
    vpternlogq zmm12,zmm13,zmm16,0xfe
    vpternlogq zmm12,zmm17,zmm19,0xfe
    vpaddq zmm11,zmm11,[rip+.Li32]{1to8}
    vpsllvq zmm13,zmm1,zmm11
    vpsubq zmm14,zmm14,[rip+.Li32]{1to8}
    vpaddq zmm15,zmm15,[rip+.Li32]{1to8}
    vpsubq zmm18,zmm18,[rip+.Li32]{1to8}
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
    vpaddq zmm8,zmm8,zmm26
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
1:  vpxorq zmm0,zmm24,[rsi+r9]
    vpaddq zmm0,zmm0,zmm4
    vpsrlq zmm4,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [r11+r9],zmm0
    add r9,64
    dec r10d
    jnz 1b
    mov rsi,r11
    lea rax,[r11+r9-64]
    vpxorq zmm24,zmm24,zmm24
    vpxorq zmm25,zmm25,zmm25
    jmp .Lvalue_ready

.p2align 4
.Lvalue_scaled:
    vpbroadcastq zmm26,[rip+.Lbias_low]
    call .Lvalue_biased
    vmulpd zmm0{k2},zmm0,[rip+.Lscale_low]{1to8}
    ret

.p2align 5
.Lmagnitude:
    mov eax,ecx
    shl eax,6
    vmovdqa64 zmm0,[rsi+rax-64]
    vptestmq k1,zmm0,[rip+.Ltop]{1to8}
    vpxorq zmm4,zmm4,zmm4
    vpxorq zmm5,zmm5,zmm5
    xor eax,eax
1:  vmovdqa64 zmm0,[rsi+rax]
    vpsubq zmm0{k1},zmm4,zmm0
    vpaddq zmm0,zmm0,zmm5
    vpsraq zmm5,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi+rax],zmm0
    add rax,64
    dec ecx
    jnz 1b
    ret

.p2align 5
.Lwide_times:
    lea eax,[rcx+r8]
    vpxorq zmm0,zmm0,zmm0
    mov r9,rdi
1:  vmovdqa64 [r9],zmm0
    add r9,64
    dec eax
    jnz 1b
    lea r10d,[rcx+r8]
    push rdi
2:  vmovdqa64 zmm1,[rsi]
    vpxorq zmm3,zmm3,zmm3
    xor eax,eax
    mov r9d,r8d
3:  vmovdqa64 zmm2,[rdx+rax]
    vpaddq zmm4,zmm3,[rdi+rax]
    vpxorq zmm3,zmm3,zmm3
    vpmadd52luq zmm4,zmm1,zmm2
    vpmadd52huq zmm3,zmm1,zmm2
    vmovdqa64 [rdi+rax],zmm4
    add rax,64
    dec r9d
    jnz 3b
    vpaddq zmm3,zmm3,[rdi+rax]
    vmovdqa64 [rdi+rax],zmm3
    add rsi,64
    add rdi,64
    dec ecx
    jnz 2b
    pop rdi
    vpxorq zmm3,zmm3,zmm3
4:  vpaddq zmm0,zmm3,[rdi]
    vpsrlq zmm3,zmm0,52
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rdi],zmm0
    add rdi,64
    dec r10d
    jnz 4b
    ret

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
SLOT px, 1
SLOT py, 1
SLOT s1, 1
SLOT s2, 1
SLOT s3, 1
SLOT s4, 1
SLOT turn, 2
SLOT c0, 2
SLOT c1, 2
SLOT c2, 2
SLOT A, 2
SLOT B, 2
SLOT C, 2
SLOT mid, 2
SLOT ix, 2
SLOT iy, 2
SLOT iz, 2
SLOT dx, 2
SLOT dy, 2
SLOT u0, 3
SLOT u1, 3
SLOT w0, 3
SLOT w1, 3
SLOT rest, 5
SLOT last, 5
SLOT dist, 4
SLOT AB, 3
SLOT P, 9
SLOT Q, 9
SLOT keep, 10
SLOT saveW, 10
SLOT square, 9
SLOT first, 20
SLOT second, 20
SLOT W, 20
SLOT F, 11
SLOT t1, 20
SLOT t2, 20
SLOT t3, 20
SLOT t4, 20
SLOT scratch, 40
SLOT big1, 40
SLOT big2, 40
SLOT big3, 40
SLOT deep, 1
SLOT mask, 1
SLOT r1, 1
SLOT r2, 1
SLOT rl, 1
SLOT pr, 1
SLOT turnv, 1
SLOT nested, 1
SLOT negative, 1
SLOT left, 1
SLOT right, 1
SLOT va, 1
SLOT vb, 1
SLOT wa, 1
SLOT wb, 1
SLOT ws, 1
SLOT den, 1
SLOT e1, 1
SLOT e2, 1
SLOT scale, 1
SLOT ox, 1
SLOT oy, 1
SLOT ol, 1
.set FRAME,at

.macro CALL2 fn, out, x, y
    lea rdi,[rsp+F_\out]
    lea rsi,[rsp+F_\x]
    lea rdx,[rsp+F_\y]
    call .L\fn
.endm
.macro CALL1 fn, out, x
    lea rdi,[rsp+F_\out]
    lea rsi,[rsp+F_\x]
    call .L\fn
.endm
.macro CALL4 fn, out, x, y, z, w
    lea r8,[rsp+F_\z]
    lea r9,[rsp+F_\w]
    CALL2 \fn, \out, \x, \y
.endm
.macro ADDN n, out, x, y
    mov ecx,\n
    CALL2 add_digits, \out, \x, \y
.endm
.macro SUBN n, out, x, y
    mov ecx,\n
    CALL2 sub_digits, \out, \x, \y
.endm
.macro NEGN n, out, x
    mov ecx,\n
    CALL1 negate_digits, \out, \x
.endm
.macro VALUE n, x
    lea rsi,[rsp+F_\x]
    mov ecx,\n
    call .Lvalue
.endm
.macro PUT1 name, r
    vpandq zmm0,zmm\r,zmm31
    vmovdqa64 [rsp+F_\name],zmm0
.endm
.macro PUT2 name, r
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
.macro ROOT_OF name, r
    vcvtqq2pd zmm0,zmm\r
    vsqrtpd zmm0,zmm0
    vmovapd [rsp+F_\name],zmm0
.endm
.macro SAVE name, r
    vmovapd [rsp+F_\name],zmm\r
.endm
.macro FETCH r, name
    vmovapd zmm\r,[rsp+F_\name]
.endm
.macro COPY n, out, x
    .set i,0
    .rept \n
    COPY_ONE %i, \out, \x
    .set i,i+1
    .endr
.endm
.macro COPY_ONE o, out, x
    vmovdqa64 zmm0,[rsp+F_\x+64*\o]
    vmovdqa64 [rsp+F_\out+64*\o],zmm0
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

.macro JOIN a, b, sum, mask
    FETCH 1, \a
    FETCH 2, \b
    vaddpd zmm0,zmm1,zmm2
    SAVE \sum, 0
    SAME \mask, 1, 2
    cmp \mask,255
.endm
.macro MERGE out, a, b, mask
    vmovapd zmm1,[rsp+F_\a]
    vsubpd zmm1,zmm1,[rsp+F_\b]
    vdivpd zmm0,zmm0,zmm1
    kmovb k1,\mask
    vmovapd zmm0{k1},[rsp+F_\out]
    vmovapd [rsp+F_\out],zmm0
.endm

.macro PAIR out, x, y, nin, squares, scales, nout
    LOCAL same
    VALUE \nin, \x
    vmulpd zmm0,zmm0,[rsp+F_r1]
    SAVE va, 0
    VALUE \nin, \y
    vmulpd zmm0,zmm0,[rsp+F_r2]
    SAVE vb, 0
    CALL1 \squares, t1, \x
    CALL2 \scales, first, t1, A
    CALL1 \squares, t1, \y
    CALL2 \scales, second, t1, B
    JOIN va, vb, \out, r13d
    je same
    SUBN \nout, t1, first, second
    VALUE \nout, t1
    MERGE \out, va, vb, r13d
same:
.endm

.macro WIDE_SQUARE out, x, n
    mov ecx,\n
    CALL1 magnitude, t4, \x
    lea rdi,[rsp+F_\out]
    lea rsi,[rsp+F_t4]
    mov rdx,rsi
    mov ecx,\n
    mov r8d,\n
    call .Lwide_times
.endm
.macro WIDE_TIMES out, x, nx, y, ny
    lea rdi,[rsp+F_\out]
    lea rsi,[rsp+F_\x]
    lea rdx,[rsp+F_\y]
    mov ecx,\nx
    mov r8d,\ny
    call .Lwide_times
.endm
.macro DEEP_MERGE out, a, b, mask, digits
    SUBN \digits, big3, big1, big2
    lea rsi,[rsp+F_big3]
    mov ecx,\digits
    call .Lvalue_scaled
    FETCH 1, \a
    vsubpd zmm1,zmm1,[rsp+F_\b]
    vmulpd zmm1,zmm1,[rip+.Lscale_low]{1to8}
    vdivpd zmm0,zmm0,zmm1
    kmovb k1,\mask
    vmovapd zmm0{k1},[rsp+F_\out]
    SAVE \out, 0
.endm
.macro WHOLE out, nw, nf, ww, ff, fp, nr
    LOCAL same
    VALUE \nw, W
    SAVE wa, 0
    VALUE \nf, F
    vmulpd zmm0,zmm0,[rsp+F_pr]
    SAVE wb, 0
    JOIN wa, wb, \out, r13d
    je same
    CALL1 \ww, t1, W
    CALL1 \ff, t2, F
    CALL2 \fp, t3, t2, AB
    SUBN \nr, t4, t1, t3
    VALUE \nr, t4
    MERGE \out, wa, wb, r13d
same:
.endm

.macro CALL2S fn, out, x, y
    lea rdi,[rsp+F_shift+F_\out]
    lea rsi,[rsp+F_shift+F_\x]
    lea rdx,[rsp+F_shift+F_\y]
    call .L\fn
.endm
.macro CALL1S fn, out, x
    lea rdi,[rsp+F_shift+F_\out]
    lea rsi,[rsp+F_shift+F_\x]
    call .L\fn
.endm
.macro BLEND_DIGIT o, x, y
    vmovdqa64 zmm0,[rsp+F_\y+64*\o]
    vmovdqa64 [rsp+F_\x+64*\o]{k3},zmm0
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
    mov r15d,esi
    xor r12d,r12d
    lea r11,[rsp+F_scratch]
    vpbroadcastq zmm31,[rip+.Ldigit]
.endm
.macro LEAVE_KERNEL
    movzx eax,r12b
    lea rsp,[rbp-40]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
.endm
.macro BAD_IF_ZERO r
    vpxorq zmm1,zmm1,zmm1
    vcmppd k1,zmm\r,zmm1,0
    kmovb eax,k1
    or r12d,eax
.endm
.macro BAD_IF_NEGATIVE name, digits
    vmovdqa64 zmm0,[rsp+F_\name+64*(\digits-1)]
    vptestmq k1,zmm0,[rip+.Ltop]{1to8}
    kmovb eax,k1
    or r12d,eax
.endm

.macro TRIPLE out, x, y, z, nin, squares, scales, nout, doubled, nf, ww, ff, fp, nr
    LOCAL same
    PAIR left, \x, \y, \nin, \squares, \scales, \nout
    VALUE \nin, \z
    vmulpd zmm0,zmm0,[rsp+F_rl]
    SAVE right, 0
    JOIN left, right, \out, r14d
    je same
    CALL1 \squares, t1, \z
    CALL2 \scales, t2, t1, C
    ADDN \nout, W, first, second
    SUBN \nout, W, W, t2
    CALL2 \doubled, F, \x, \y
    ADDN \nf, F, F, F
    WHOLE ws, \nout, \nf, \ww, \ff, \fp, \nr
    FETCH 0, ws
    MERGE \out, left, right, r14d
same:
.endm

.macro WEIGH l0, l1, l2
    CALL4 minus_2_1_2_1_2, ix, c2, \l1, c1, \l2
    CALL4 minus_2_1_2_1_2, iy, c0, \l2, c2, \l0
    CALL4 minus_2_1_2_1_2, iz, c1, \l0, c0, \l1
.endm

.globl av_exact_sss
.hidden av_exact_sss
.type av_exact_sss,@function
.p2align 6
av_exact_sss:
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
    PUT2 c0, 16
    vpsubq zmm20,zmm20,zmm26
    vpsubq zmm21,zmm21,zmm27
    vmovdqa64 zmm26,[rbx+4*64]
    vmovdqa64 zmm27,[rbx+5*64]
    CROSS 16, 26, 27, 22, 23
    PUT2 c1, 16
    vpsubq zmm22,zmm22,zmm26
    vpsubq zmm23,zmm23,zmm27
    vmovdqa64 zmm26,[rbx+8*64]
    vmovdqa64 zmm27,[rbx+9*64]
    CROSS 16, 26, 27, 24, 25
    PUT2 c2, 16
    vpsubq zmm24,zmm24,zmm26
    vpsubq zmm25,zmm25,zmm27
    PUT1 a0, 20
    PUT1 b0, 21
    PUT1 a1, 22
    PUT1 b1, 23
    PUT1 a2, 24
    PUT1 b2, 25
    DOT 18, 20, 21, 20, 21
    PUT2 A, 18
    ROOT_OF r1, 18
    DOT 18, 22, 23, 22, 23
    PUT2 B, 18
    ROOT_OF r2, 18
    DOT 18, 24, 25, 24, 25
    PUT2 C, 18
    ROOT_OF rl, 18
    CROSS 16, 22, 23, 24, 25
    PUT2 ix, 16
    CROSS 16, 24, 25, 20, 21
    PUT2 iy, 16
    CROSS 16, 20, 21, 22, 23
    PUT2 iz, 16
    CALL2 times_2_2_3, AB, A, B
    VALUE 3, AB
    vsqrtpd zmm0,zmm0
    SAVE pr, 0
    TRIPLE den, ix, iy, iz, 2, square_2_3, times_3_2_4, 4, times_2_2_3, 3, square_4_8, square_3_5, times_5_3_8, 8
    FETCH 0, den
    BAD_IF_ZERO 0
    test r15d,2
    jz 1f
    WEIGH b0, b1, b2
    TRIPLE oy, ix, iy, iz, 2, square_2_4, times_4_2_5, 5, times_2_2_4, 4, square_5_10, square_4_8, times_8_3_10, 10
    FETCH 0, oy
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+ROW_Y],zmm0
1:  test r15d,5
    jz .Lsss_done
    WEIGH a0, a1, a2
    test r15d,1
    jz 1f
    TRIPLE ox, ix, iy, iz, 2, square_2_4, times_4_2_5, 5, times_2_2_4, 4, square_5_10, square_4_8, times_8_3_10, 10
    FETCH 0, ox
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+ROW_X],zmm0
1:  test r15d,4
    jz .Lsss_done
    CALL4 plus_2_1_2_1_3, rest, ix, b0, iy, b1
    CALL2 times_2_1_3, t1, iz, b2
    ADDN 3, rest, rest, t1
    PAIR left, ix, iy, 2, square_2_4, times_4_2_5, 5
    CALL1 square_2_4, t1, iz
    CALL2 times_4_2_5, P, t1, C
    CALL1 square_3_5, Q, rest
    VALUE 2, iz
    vmulpd zmm0,zmm0,[rsp+F_rl]
    SAVE e1, 0
    VALUE 3, rest
    SAVE e2, 0
    JOIN e1, e2, right, r13d
    je 1f
    SUBN 5, t1, P, Q
    VALUE 5, t1
    MERGE right, e1, e2, r13d
1:  JOIN left, right, ol, r14d
    je .Lsss_lower
    ADDN 5, W, first, second
    SUBN 5, W, W, P
    SUBN 5, W, W, Q
    CALL2 times_2_2_4, F, ix, iy
    ADDN 4, F, F, F
    CALL2 times_3_2_5, t1, rest, iz
    ADDN 5, t1, t1, t1
    NEGN 5, keep, t1
    WHOLE e1, 5, 4, square_5_10, square_4_8, times_8_3_10, 10
    VALUE 5, keep
    vmulpd zmm0,zmm0,[rsp+F_rl]
    SAVE e2, 0
    JOIN e1, e2, ws, r13d
    je 1f
    mov [rsp+F_scale],r13d
    CALL1 square_5_10, t1, W
    CALL1 square_4_8, t2, F
    CALL2 times_8_3_10, t3, t2, AB
    ADDN 10, t1, t1, t3
    CALL1 square_5_9, t2, keep
    CALL2 times_9_2_10, t3, t2, C
    SUBN 10, second, t1, t3
    CALL2 times_5_4_9, t2, W, F
    ADDN 9, F, t2, t2
    COPY 10, W, second
    WHOLE nested, 10, 9, square_10_20, square_9_17, times_17_3_20, 20
    mov r13d,[rsp+F_scale]
    FETCH 0, nested
    MERGE ws, e1, e2, r13d
1:  FETCH 0, ws
    MERGE ol, left, right, r14d
.Lsss_lower:
    FETCH 0, ol
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+ROW_L],zmm0
.Lsss_done:
    LEAVE_KERNEL
.size av_exact_sss,.-av_exact_sss

.macro NEGATIVE_ONE name, r
    vpxorq zmm0,zmm0,zmm0
    vpsubq zmm0,zmm0,zmm\r
    vpandq zmm0,zmm0,zmm31
    vmovdqa64 [rsp+F_\name],zmm0
.endm

.macro NESTED_SUM out, f1, f0, whole
    LOCAL same
    CALL4 plus_4_1_3_2_5, P, dist, \f1, u1, \whole
    CALL4 plus_4_1_3_2_5, Q, dist, \f0, u0, \whole
    PAIR left, P, Q, 5, square_5_9, times_9_2_10, 10
    VALUE 2, \whole
    vptestmq k1,zmm0,zmm0
    vpxorq zmm0{k1},zmm0,[rsp+F_negative]
    vmulpd zmm0,zmm0,[rsp+F_rl]
    vmulpd zmm0,zmm0,[rsp+F_nested]
    SAVE right, 0
    JOIN left, right, \out, r14d
    je same
    CALL1 square_2_4, t1, \whole
    CALL2 times_5_4_9, square, last, t1
    CALL2 times_9_2_10, t2, square, mid
    ADDN 10, W, first, second
    SUBN 10, W, W, t2
    CALL2 times_5_5_9, F, P, Q
    ADDN 9, F, F, F
    SUBN 9, F, F, square
    WHOLE ws, 10, 9, square_10_20, square_9_17, times_17_3_20, 20
    FETCH 0, ws
    MERGE \out, left, right, r14d
same:
.endm

.globl av_exact_pss
.hidden av_exact_pss
.type av_exact_pss,@function
.p2align 6
av_exact_pss:
    ENTER_KERNEL
    vmovdqa64 zmm24,[rbx+2*64]
    vmovdqa64 zmm25,[rbx+3*64]
    vmovdqa64 zmm26,[rbx+8*64]
    vmovdqa64 zmm27,[rbx+9*64]
    vpsubq zmm20,zmm24,[rbx+4*64]
    vpsubq zmm21,zmm25,[rbx+5*64]
    vpsubq zmm22,zmm26,[rbx+6*64]
    vpsubq zmm23,zmm27,[rbx+7*64]
    PUT1 a0, 20
    PUT1 b0, 21
    PUT1 a1, 22
    PUT1 b1, 23
    NEGATIVE_ONE s1, 20
    NEGATIVE_ONE s2, 21
    NEGATIVE_ONE s3, 22
    NEGATIVE_ONE s4, 23
    vmovdqa64 zmm28,[rbx]
    vmovdqa64 zmm29,[rbx+64]
    PUT1 px, 28
    PUT1 py, 29
    CROSS 16, 22, 23, 20, 21
    vptestnmq k1,zmm16,zmm16
    kmovb eax,k1
    mov [rsp+F_e1],eax
    cmp eax,255
    je .Lpss_parallel
    PUT2 turn, 16
    vcvtqq2pd zmm0,zmm16
    SAVE turnv, 0
    vpsraq zmm0,zmm16,63
    vpxorq zmm0,zmm0,[rbx+ROW_FLIP]
    vpandq zmm0,zmm0,[rip+.Lsign]{1to8}
    SAVE negative, 0
    CROSS 17, 21, 20, 25, 24
    PUT2 c0, 17
    CROSS 17, 22, 23, 26, 27
    PUT2 c1, 17
    DOT 18, 20, 21, 20, 21
    PUT2 A, 18
    ROOT_OF r1, 18
    DOT 18, 22, 23, 22, 23
    PUT2 B, 18
    ROOT_OF r2, 18
    DOT 19, 20, 21, 22, 23
    PUT2 mid, 19
    vcvtqq2pd zmm0,zmm19
    SAVE e2, 0
    CALL4 plus_2_1_2_1_2, ix, c1, a0, c0, a1
    CALL4 plus_2_1_2_1_2, iy, c1, b0, c0, b1
    CALL2 times_2_1_2, dx, turn, px
    SUBN 2, dx, ix, dx
    CALL2 times_2_1_2, dy, turn, py
    SUBN 2, dy, iy, dy
    vmovdqa64 zmm0,[rsp+F_dx]
    vporq zmm0,zmm0,[rsp+F_dx+64]
    vporq zmm0,zmm0,[rsp+F_dy]
    vporq zmm0,zmm0,[rsp+F_dy+64]
    vptestnmq k1,zmm0,zmm0
    kmovb eax,k1
    mov [rsp+F_e1+4],eax
    or eax,[rsp+F_e1]
    cmp eax,255
    je .Lpss_corners
    CALL4 plus_2_1_2_1_3, u0, dx, s1, dy, s2
    CALL4 plus_2_1_2_1_3, u1, dx, s3, dy, s4
    CALL4 plus_2_1_2_1_3, w0, dy, a0, dx, s2
    CALL4 plus_2_1_2_1_3, w1, dy, a1, dx, s4
    CALL2 times_3_3_5, t1, w0, w1
    ADDN 5, t1, t1, t1
    NEGN 5, last, t1
    BAD_IF_NEGATIVE last, 5
    CALL1 square_2_4, t1, dx
    CALL1 square_2_4, t2, dy
    ADDN 4, dist, t1, t2
    CALL2 times_2_2_3, AB, A, B
    VALUE 3, AB
    vsqrtpd zmm0,zmm0
    SAVE pr, 0
    JOIN pr, e2, nested, r13d
    je 1f
    CALL1 square_2_3, t1, mid
    SUBN 3, t2, AB, t1
    VALUE 3, t2
    MERGE nested, pr, e2, r13d
1:  FETCH 0, nested
    vsqrtpd zmm0,zmm0
    SAVE nested, 0
    VALUE 5, last
    vsqrtpd zmm0,zmm0
    SAVE rl, 0
    PAIR left, u1, u0, 3, square_3_5, times_5_2_6, 6
    vbroadcastsd zmm0,[rip+.Lone]
    vporq zmm0,zmm0,[rsp+F_negative]
    vmulpd zmm0,zmm0,[rsp+F_rl]
    vmulpd zmm0,zmm0,[rsp+F_nested]
    SAVE right, 0
    JOIN left, right, scale, r14d
    je 1f
    CALL2 times_5_2_6, t2, last, mid
    ADDN 6, W, first, second
    SUBN 6, W, W, t2
    CALL2 times_3_3_5, F, u1, u0
    ADDN 5, F, F, F
    SUBN 5, F, F, last
    WHOLE ws, 6, 5, square_6_12, square_5_10, times_10_3_12, 12
    FETCH 0, ws
    MERGE scale, left, right, r14d
1:  FETCH 0, scale
    vmulpd zmm0,zmm0,[rsp+F_turnv]
    SAVE den, 0
    BAD_IF_ZERO 0
    test r15d,2
    jz 1f
    NESTED_SUM oy, b1, b0, iy
    FETCH 0, oy
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+ROW_Y],zmm0
1:  test r15d,1
    jz 1f
    NESTED_SUM ox, a1, a0, ix
    FETCH 0, ox
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+ROW_X],zmm0
1:  test r15d,4
    jz .Lpss_corners
    CALL4 plus_4_1_3_2_5, P, dist, a1, u1, ix
    CALL4 plus_4_1_3_2_5, Q, dist, a0, u0, ix
    CALL2 times_4_2_5, rest, dist, turn
    FETCH 0, scale
    vpxorq zmm1,zmm1,zmm1
    vcmppd k3,zmm0,zmm1,1
    NEGN 5, t1, rest
    .set i,0
    .rept 5
    BLEND_DIGIT %i, rest, t1
    .set i,i+1
    .endr
    PAIR e2, P, Q, 5, square_5_9, times_9_2_10, 10
    CALL1 square_5_10, keep, rest
    CALL2 times_5_5_9, t1, P, Q
    ADDN 9, F, t1, t1
    ADDN 10, W, first, second
    VALUE 5, rest
    SAVE ws, 0
    JOIN e2, ws, left, r14d
    je 1f
    COPY 10, saveW, W
    SUBN 10, W, W, keep
    FETCH 0, ws
    SAVE ol, 0
    mov [rsp+F_ox],r14d
    WHOLE oy, 10, 9, square_10_20, square_9_17, times_17_3_20, 20
    COPY 10, W, saveW
    mov r14d,[rsp+F_ox]
    FETCH 0, oy
    MERGE left, e2, ol, r14d
1:  VALUE 2, ix
    vptestmq k1,zmm0,zmm0
    vpxorq zmm0{k1},zmm0,[rsp+F_negative]
    vmulpd zmm0,zmm0,[rsp+F_rl]
    vmulpd zmm0,zmm0,[rsp+F_nested]
    SAVE right, 0
    JOIN left, right, ol, r14d
    je .Lpss_lower
    CALL1 square_2_4, t1, ix
    CALL2 times_5_4_9, square, last, t1
    CALL2 times_9_2_10, t2, square, mid
    ADDN 10, W, W, keep
    SUBN 10, W, W, t2
    SUBN 9, F, F, square
    WHOLE e2, 10, 9, square_10_20, square_9_17, times_17_3_20, 20
    CALL2 times_5_5_9, t1, rest, P
    ADDN 9, P, t1, t1
    CALL2 times_5_5_9, t1, rest, Q
    ADDN 9, Q, t1, t1
    PAIR ox, P, Q, 9, square_9_18, times_18_2_20, 20
    JOIN ox, e2, ws, r13d
    mov eax,r13d
    or eax,r14d
    cmp eax,255
    je 1f
    mov [rsp+F_mask],r13d
    CALL1 square_10_20, t1, W
    CALL1 square_9_17, t2, F
    CALL2 times_17_3_20, t3, t2, AB
    ADDN 20, first, first, second
    SUBN 20, first, first, t1
    SUBN 20, first, first, t3
    CALL2 times_9_9_18, t1, P, Q
    CALL2 times_10_9_18, t2, W, F
    SUBN 18, t1, t1, t2
    ADDN 18, second, t1, t1
    VALUE 20, first
    SAVE va, 0
    VALUE 18, second
    vmulpd zmm0,zmm0,[rsp+F_pr]
    SAVE vb, 0
    JOIN va, vb, deep, r13d
    je 2f
    WIDE_SQUARE big1, first, 20
    WIDE_SQUARE big3, second, 18
    WIDE_TIMES big2, big3, 36, AB, 3
    vpxorq zmm0,zmm0,zmm0
    vmovdqa64 [rsp+F_big2+39*64],zmm0
    DEEP_MERGE deep, va, vb, r13d, 40
2:  FETCH 0, deep
    mov r13d,[rsp+F_mask]
    MERGE ws, ox, e2, r13d
1:  FETCH 0, ws
    MERGE ol, left, right, r14d
.Lpss_lower:
    FETCH 0, ol
    vdivpd zmm0,zmm0,[rsp+F_den]
    vmovapd [rbx+ROW_L],zmm0
.Lpss_corners:
    mov eax,[rsp+F_e1+4]
    test eax,eax
    jz 1f
    mov ecx,[rsp+F_e1]
    not ecx
    and eax,ecx
    mov [rsp+F_e1+4],eax
    not eax
    and r12d,eax
    VALUE 2, ix
    vdivpd zmm0,zmm0,[rsp+F_turnv]
    mov eax,[rsp+F_e1+4]
    kmovb k1,eax
    vmovapd [rbx+ROW_X]{k1},zmm0
    vmovapd [rbx+ROW_L]{k1},zmm0
    VALUE 2, iy
    vdivpd zmm0,zmm0,[rsp+F_turnv]
    mov eax,[rsp+F_e1+4]
    kmovb k1,eax
    vmovapd [rbx+ROW_Y]{k1},zmm0
1:  cmp dword ptr [rsp+F_e1],0
    je .Lpss_done
.Lpss_parallel:
    mov eax,[rsp+F_e1]
    not eax
    and r12d,eax
    vmovdqa64 zmm20,[rbx+2*64]
    vmovdqa64 zmm21,[rbx+3*64]
    vmovdqa64 zmm24,[rbx+4*64]
    vmovdqa64 zmm25,[rbx+5*64]
    vpsubq zmm20,zmm20,zmm24
    vpsubq zmm21,zmm21,zmm25
    vmovdqa64 zmm26,[rbx+6*64]
    vmovdqa64 zmm27,[rbx+7*64]
    vmovdqa64 zmm28,[rbx]
    vmovdqa64 zmm29,[rbx+64]
    vpsubq zmm16,zmm26,zmm24
    vpsubq zmm17,zmm27,zmm25
    CROSS 18, 21, 20, 17, 16
    vpabsq zmm18,zmm18
    PUT2 C, 18
    vcvtqq2pd zmm0,zmm18
    SAVE e2, 0
    vpsubq zmm16,zmm28,zmm24
    vpsubq zmm17,zmm29,zmm25
    CROSS 18, 20, 21, 16, 17
    PUT2 c0, 18
    vpsubq zmm16,zmm28,zmm26
    vpsubq zmm17,zmm29,zmm27
    CROSS 18, 21, 20, 17, 16
    PUT2 c1, 18
    DOT 18, 20, 21, 20, 21
    PUT2 B, 18
    vcvtqq2pd zmm0,zmm18
    vaddpd zmm1,zmm0,zmm0
    SAVE den, 1
    vsqrtpd zmm0,zmm0
    vmulpd zmm0,zmm0,[rsp+F_e2]
    SAVE e2, 0
    vpmuldq zmm18,zmm20,zmm20
    PUT2 ix, 18
    vpmuldq zmm18,zmm20,zmm21
    PUT2 iy, 18
    vpmuldq zmm18,zmm21,zmm21
    PUT2 iz, 18
    vpaddq zmm20,zmm20,zmm20
    vpaddq zmm21,zmm21,zmm21
    vpternlogd zmm0,zmm0,zmm0,0xff
    vpxorq zmm0,zmm0,[rbx+ROW_FLIP]
    vpxorq zmm20,zmm20,zmm0
    vpsubq zmm20,zmm20,zmm0
    vpxorq zmm21,zmm21,zmm0
    vpsubq zmm21,zmm21,zmm0
    PUT1 s1, 20
    PUT1 s2, 21
    vpaddq zmm20,zmm28,zmm28
    vpaddq zmm21,zmm29,zmm29
    PUT1 px, 20
    PUT1 py, 21
    vpaddq zmm22,zmm24,zmm26
    vpaddq zmm23,zmm25,zmm27
    PUT1 a1, 22
    PUT1 b1, 23
    vpsubq zmm22,zmm22,zmm20
    vpsubq zmm23,zmm23,zmm21
    PUT1 a2, 22
    PUT1 b2, 23
    CALL2 times_2_2_3, AB, c0, c1
    vmovdqa64 zmm0,[rsp+F_AB+2*64]
    vptestmq k1,zmm0,[rip+.Ltop]{1to8}
    kmovb eax,k1
    and eax,[rsp+F_e1]
    or r12d,eax
    VALUE 3, AB
    vsqrtpd zmm0,zmm0
    SAVE pr, 0
    test r15d,2
    jz 1f
    CALL4 minus_2_1_2_1_2, dx, ix, b1, iy, a2
    CALL2 times_2_1_2, dy, iz, py
    ADDN 2, dx, dx, dy
    call .Lparallel_sum_y
    vdivpd zmm0,zmm0,[rsp+F_den]
    mov eax,[rsp+F_e1]
    kmovb k1,eax
    vmovapd [rbx+ROW_Y]{k1},zmm0
1:  test r15d,5
    jz .Lpss_done
    CALL4 minus_2_1_2_1_2, dx, iz, a1, iy, b2
    CALL2 times_2_1_2, dy, ix, px
    ADDN 2, dx, dx, dy
    COPY 1, s2, s1
    call .Lparallel_sum_y
    vmovapd zmm1,zmm0
    vdivpd zmm1,zmm1,[rsp+F_den]
    mov eax,[rsp+F_e1]
    kmovb k1,eax
    test r15d,1
    jz 1f
    vmovapd [rbx+ROW_X]{k1},zmm1
1:  test r15d,4
    jz .Lpss_done
    CALL1 square_2_3, t1, C
    CALL2 times_3_2_4, t2, t1, B
    ADDN 4, W, P, Q
    SUBN 4, W, W, t2
    CALL2 times_2_1_3, F, dx, s2
    ADDN 3, F, F, F
    JOIN left, e2, ol, r14d
    je 2f
    VALUE 4, W
    SAVE wa, 0
    VALUE 3, F
    vmulpd zmm0,zmm0,[rsp+F_pr]
    SAVE wb, 0
    JOIN wa, wb, ws, r13d
    je 1f
    CALL1 square_4_8, t1, W
    CALL1 square_3_5, t2, F
    CALL2 times_5_3_8, t3, t2, AB
    SUBN 8, t4, t1, t3
    VALUE 8, t4
    MERGE ws, wa, wb, r13d
1:  FETCH 0, ws
    MERGE ol, left, e2, r14d
2:  FETCH 0, ol
    vdivpd zmm0,zmm0,[rsp+F_den]
    mov eax,[rsp+F_e1]
    kmovb k1,eax
    vmovapd [rbx+ROW_L]{k1},zmm0
.Lpss_done:
    LEAVE_KERNEL
.size av_exact_pss,.-av_exact_pss

.p2align 5
.Lparallel_sum_y:
    .set F_shift,8
    CALL1S square_1_2, t1, s2
    CALL2S times_3_2_4, P, AB, t1
    CALL1S square_2_4, Q, dx
    lea rsi,[rsp+F_shift+F_s2]
    mov ecx,1
    call .Lvalue
    vmulpd zmm0,zmm0,[rsp+F_shift+F_pr]
    vmovapd [rsp+F_shift+F_va],zmm0
    lea rsi,[rsp+F_shift+F_dx]
    mov ecx,2
    call .Lvalue
    vmovapd [rsp+F_shift+F_vb],zmm0
    vmovapd zmm1,[rsp+F_shift+F_va]
    vmovapd zmm2,zmm0
    vaddpd zmm0,zmm1,zmm2
    vmovapd [rsp+F_shift+F_left],zmm0
    SAME r13d, 1, 2
    cmp r13d,255
    je 1f
    mov ecx,4
    CALL2S sub_digits, t1, P, Q
    lea rsi,[rsp+F_shift+F_t1]
    mov ecx,4
    call .Lvalue
    vmovapd zmm1,[rsp+F_shift+F_va]
    vsubpd zmm1,zmm1,[rsp+F_shift+F_vb]
    vdivpd zmm0,zmm0,zmm1
    kmovb k1,r13d
    vmovapd zmm0{k1},[rsp+F_shift+F_left]
    vmovapd [rsp+F_shift+F_left],zmm0
1:  ret

.macro PPS_CENTRE out, whole, factor
    LOCAL same
    VALUE 4, \whole
    SAVE va, 0
    VALUE 1, \factor
    vmulpd zmm0,zmm0,[rsp+F_rl]
    SAVE vb, 0
    JOIN va, vb, \out, r13d
    je same
    CALL1 square_4_7, t1, \whole
    CALL1 square_1_2, t2, \factor
    CALL2 times_5_2_7, t3, last, t2
    SUBN 7, t4, t1, t3
    VALUE 7, t4
    MERGE \out, va, vb, r13d
same:
.endm

.globl av_exact_pps
.hidden av_exact_pps
.type av_exact_pps,@function
.p2align 6
av_exact_pps:
    ENTER_KERNEL
    vmovdqa64 zmm16,[rbx]
    vmovdqa64 zmm17,[rbx+64]
    vmovdqa64 zmm18,[rbx+2*64]
    vmovdqa64 zmm19,[rbx+3*64]
    vmovdqa64 zmm24,[rbx+6*64]
    vmovdqa64 zmm25,[rbx+7*64]
    vpsubq zmm20,zmm25,[rbx+5*64]
    vmovdqa64 zmm21,[rbx+4*64]
    vpsubq zmm21,zmm21,zmm24
    vpsubq zmm22,zmm19,zmm17
    vpsubq zmm23,zmm16,zmm18
    PUT1 a1, 22
    PUT1 b1, 23
    vpaddq zmm26,zmm16,zmm18
    vpaddq zmm27,zmm17,zmm19
    PUT1 a2, 26
    PUT1 b2, 27
    vmovdqa64 zmm1,[rbx+ROW_FLIP]
    vpxorq zmm26,zmm22,zmm1
    vpsubq zmm26,zmm26,zmm1
    PUT1 s1, 26
    vpxorq zmm26,zmm23,zmm1
    vpsubq zmm26,zmm26,zmm1
    PUT1 s2, 26
    DOT 28, 20, 21, 20, 21
    PUT2 C, 28
    ROOT_OF pr, 28
    DOT 28, 20, 21, 22, 23
    PUT2 dx, 28
    vmovdqa64 zmm1,[rbx+ROW_FLIP]
    vpxorq zmm26,zmm28,zmm1
    vpsubq zmm26,zmm26,zmm1
    PUT2 iz, 26
    CROSS 29, 22, 23, 20, 21
    PUT2 dy, 29
    vptestnmq k1,zmm29,zmm29
    kmovb eax,k1
    mov [rsp+F_e1],eax
    vcvtqq2pd zmm0,zmm29
    vbroadcastsd zmm1,[rip+.Lone]
    vdivpd zmm1,zmm1,zmm0
    vmulpd zmm1,zmm1,zmm1
    SAVE scale, 1
    vpsubq zmm16,zmm16,zmm24
    vpsubq zmm17,zmm17,zmm25
    DOT 28, 20, 21, 16, 17
    vpsubq zmm18,zmm18,zmm24
    vpsubq zmm19,zmm19,zmm25
    DOT 29, 20, 21, 18, 19
    PUT2 A, 28
    PUT2 B, 29
    vpaddq zmm29,zmm28,zmm29
    PUT2 c0, 29
    CALL1 square_2_3, w0, dx
    CALL2 times_2_2_3, w1, dx, c0
    cmp dword ptr [rsp+F_e1],255
    je .Lpps_level
    CALL1 square_2_3, u0, dy
    ADDN 3, u1, w0, u0
    CALL2 times_2_2_3, AB, A, B
    CALL2 times_3_3_5, last, u1, AB
    ADDN 5, last, last, last
    ADDN 5, last, last, last
    BAD_IF_NEGATIVE last, 5
    VALUE 5, last
    vsqrtpd zmm0,zmm0
    SAVE rl, 0
    test r15d,2
    jz 1f
    CALL4 plus_3_1_3_1_4, dist, u0, b2, w1, b1
    PPS_CENTRE oy, dist, s2
    FETCH 0, oy
    vmulpd zmm0,zmm0,[rip+.Lhalf]{1to8}
    vmulpd zmm0,zmm0,[rsp+F_scale]
    vmovapd [rbx+ROW_Y],zmm0
1:  test r15d,5
    jz .Lpps_level_check
    CALL4 plus_3_1_3_1_4, dist, u0, a2, w1, a1
    test r15d,1
    jz 1f
    PPS_CENTRE ox, dist, s1
    FETCH 0, ox
    vmulpd zmm0,zmm0,[rip+.Lhalf]{1to8}
    vmulpd zmm0,zmm0,[rsp+F_scale]
    vmovapd [rbx+ROW_X],zmm0
1:  test r15d,4
    jz .Lpps_level_check
    CALL2 times_5_2_7, P, last, C
    CALL2 times_3_2_4, rest, u1, c0
    VALUE 4, dist
    vmulpd zmm0,zmm0,[rsp+F_pr]
    SAVE va, 0
    VALUE 7, P
    vsqrtpd zmm0,zmm0
    SAVE vb, 0
    VALUE 1, s1
    vmulpd zmm0,zmm0,[rsp+F_vb]
    SAVE vb, 0
    VALUE 4, rest
    SAVE wa, 0
    VALUE 2, iz
    vmulpd zmm0,zmm0,[rsp+F_rl]
    SAVE wb, 0
    CALL1 square_4_7, t1, dist
    CALL2 times_7_2_8, first, t1, C
    CALL1 square_1_2, t2, s1
    CALL2 times_7_2_8, second, P, t2
    CALL1 square_4_8, keep, rest
    CALL1 square_2_3, t3, iz
    CALL2 times_5_3_8, saveW, last, t3
    JOIN va, vb, left, r13d
    je 2f
    SUBN 8, t1, first, second
    VALUE 8, t1
    MERGE left, va, vb, r13d
2:  JOIN wa, wb, right, r13d
    je 2f
    SUBN 8, t1, keep, saveW
    VALUE 8, t1
    MERGE right, wa, wb, r13d
2:  JOIN left, right, ol, r14d
    je .Lpps_lower
    ADDN 8, W, first, second
    SUBN 8, W, W, keep
    SUBN 8, W, W, saveW
    CALL2 times_4_1_4, F, dist, s1
    ADDN 4, F, F, F
    CALL2 times_4_2_5, t1, rest, iz
    ADDN 5, t1, t1, t1
    NEGN 5, Q, t1
    CALL2 times_7_2_8, t1, P, C
    VALUE 8, t1
    vsqrtpd zmm0,zmm0
    SAVE nested, 0
    CALL1 square_8_15, first, W
    CALL1 square_4_8, t2, F
    CALL2 times_8_8_15, second, t1, t2
    VALUE 8, W
    SAVE va, 0
    VALUE 4, F
    vmulpd zmm0,zmm0,[rsp+F_nested]
    SAVE vb, 0
    JOIN va, vb, wa, r13d
    je 2f
    SUBN 15, t1, first, second
    VALUE 15, t1
    MERGE wa, va, vb, r13d
2:  VALUE 5, Q
    vmulpd zmm0,zmm0,[rsp+F_rl]
    SAVE wb, 0
    JOIN wa, wb, ws, r13d
    je 2f
    mov [rsp+F_e1+8],r13d
    CALL1 square_5_10, t1, Q
    CALL2 times_10_5_15, t2, t1, last
    ADDN 15, t1, first, second
    SUBN 15, t1, t1, t2
    CALL2 times_8_4_11, t2, W, F
    ADDN 11, t2, t2, t2
    VALUE 15, t1
    SAVE va, 0
    VALUE 11, t2
    vmulpd zmm0,zmm0,[rsp+F_nested]
    SAVE vb, 0
    JOIN va, vb, e2, r13d
    mov eax,r13d
    or eax,r14d
    or eax,[rsp+F_e1+8]
    cmp eax,255
    je 1f
    COPY 11, second, t2
    COPY 15, first, t1
    CALL2 times_7_2_8, t3, P, C
    WIDE_SQUARE big1, first, 15
    WIDE_SQUARE big3, second, 11
    WIDE_TIMES big2, big3, 22, t3, 8
    DEEP_MERGE e2, va, vb, r13d, 30
1:  mov r13d,[rsp+F_e1+8]
    FETCH 0, e2
    MERGE ws, wa, wb, r13d
2:  FETCH 0, ws
    MERGE ol, left, right, r14d
.Lpps_lower:
    FETCH 0, ol
    vmulpd zmm0,zmm0,[rip+.Lhalf]{1to8}
    vmulpd zmm0,zmm0,[rsp+F_scale]
    vdivpd zmm0,zmm0,[rsp+F_pr]
    vmovapd [rbx+ROW_L],zmm0
.Lpps_level_check:
    cmp dword ptr [rsp+F_e1],0
    je .Lpps_done
.Lpps_level:
    mov eax,[rsp+F_e1]
    not eax
    and r12d,eax
    CALL1 square_2_3, t1, c0
    SUBN 3, w0, w0, t1
    ADDN 3, u1, w1, w1
    vmovdqa64 zmm0,[rsp+F_w1]
    vporq zmm0,zmm0,[rsp+F_w1+64]
    vporq zmm0,zmm0,[rsp+F_w1+2*64]
    vptestnmq k1,zmm0,zmm0
    kmovb eax,k1
    and eax,[rsp+F_e1]
    or r12d,eax
    VALUE 3, w1
    vbroadcastsd zmm1,[rip+.Lone]
    vdivpd zmm0,zmm1,zmm0
    SAVE scale, 0
    test r15d,2
    jz 1f
    CALL4 plus_3_1_3_1_4, dist, u1, b2, w0, b1
    VALUE 4, dist
    vmulpd zmm0,zmm0,[rip+.Lquarter]{1to8}
    vmulpd zmm0,zmm0,[rsp+F_scale]
    mov eax,[rsp+F_e1]
    kmovb k1,eax
    vmovapd [rbx+ROW_Y]{k1},zmm0
1:  test r15d,5
    jz .Lpps_done
    CALL4 plus_3_1_3_1_4, dist, u1, a2, w0, a1
    VALUE 4, dist
    SAVE va, 0
    test r15d,1
    jz 1f
    vmulpd zmm0,zmm0,[rip+.Lquarter]{1to8}
    vmulpd zmm0,zmm0,[rsp+F_scale]
    mov eax,[rsp+F_e1]
    kmovb k1,eax
    vmovapd [rbx+ROW_X]{k1},zmm0
1:  test r15d,4
    jz .Lpps_done
    CALL4 plus_3_2_3_2_4, rest, u1, c0, w0, dx
    FETCH 0, va
    vmulpd zmm0,zmm0,[rsp+F_pr]
    SAVE va, 0
    VALUE 4, rest
    SAVE vb, 0
    JOIN va, vb, ol, r13d
    je 1f
    CALL1 square_4_7, t1, dist
    CALL2 times_7_2_8, t2, t1, C
    CALL1 square_4_8, t1, rest
    SUBN 8, t3, t2, t1
    VALUE 8, t3
    MERGE ol, va, vb, r13d
1:  FETCH 0, ol
    vmulpd zmm0,zmm0,[rip+.Lquarter]{1to8}
    vmulpd zmm0,zmm0,[rsp+F_scale]
    vdivpd zmm0,zmm0,[rsp+F_pr]
    mov eax,[rsp+F_e1]
    kmovb k1,eax
    vmovapd [rbx+ROW_L]{k1},zmm0
.Lpps_done:
    LEAVE_KERNEL
.size av_exact_pps,.-av_exact_pps

.globl av_exact_ppp
.hidden av_exact_ppp
.type av_exact_ppp,@function
.p2align 6
av_exact_ppp:
    ENTER_KERNEL
    vmovdqa64 zmm16,[rbx]
    vmovdqa64 zmm17,[rbx+64]
    vmovdqa64 zmm18,[rbx+2*64]
    vmovdqa64 zmm19,[rbx+3*64]
    vmovdqa64 zmm20,[rbx+4*64]
    vmovdqa64 zmm21,[rbx+5*64]
    vpsubq zmm22,zmm16,zmm18
    vpsubq zmm23,zmm17,zmm19
    vpsubq zmm24,zmm18,zmm20
    vpsubq zmm25,zmm19,zmm21
    vpsubq zmm26,zmm16,zmm20
    vpsubq zmm27,zmm17,zmm21
    PUT1 a0, 22
    PUT1 b0, 23
    PUT1 a1, 24
    PUT1 b1, 25
    CROSS 28, 22, 23, 24, 25
    vcvtqq2pd zmm0,zmm28
    vbroadcastsd zmm1,[rip+.Lhalf]
    vdivpd zmm0,zmm1,zmm0
    SAVE scale, 0
    vpaddq zmm16,zmm16,zmm18
    vpaddq zmm17,zmm17,zmm19
    vpaddq zmm18,zmm18,zmm20
    vpaddq zmm19,zmm19,zmm21
    DOT 28, 22, 23, 16, 17
    PUT2 c0, 28
    DOT 28, 24, 25, 18, 19
    PUT2 c1, 28
    DOT 28, 22, 23, 22, 23
    PUT2 A, 28
    DOT 28, 24, 25, 24, 25
    PUT2 B, 28
    DOT 28, 26, 27, 26, 27
    PUT2 C, 28
    test r15d,2
    jz 1f
    CALL4 minus_2_1_2_1_2, iy, c1, a0, c0, a1
    VALUE 2, iy
    vmulpd zmm0,zmm0,[rsp+F_scale]
    vmovapd [rbx+ROW_Y],zmm0
1:  test r15d,5
    jz .Lppp_done
    CALL4 minus_2_1_2_1_2, ix, c0, b1, c1, b0
    VALUE 2, ix
    SAVE va, 0
    vmulpd zmm0,zmm0,[rsp+F_scale]
    vmovapd [rbx+ROW_X],zmm0
    test r15d,4
    jz .Lppp_done
    CALL2 times_2_2_3, AB, A, B
    CALL2 times_3_2_4, dist, AB, C
    VALUE 4, dist
    vsqrtpd zmm0,zmm0
    SAVE vb, 0
    CALL1 square_2_4, t1, ix
    SUBN 4, t2, t1, dist
    VALUE 4, t2
    vmulpd zmm0,zmm0,[rsp+F_scale]
    FETCH 1, va
    vaddpd zmm1,zmm1,[rsp+F_vb]
    vdivpd zmm0,zmm0,zmm1
    FETCH 2, scale
    vandpd zmm2,zmm2,[rip+.Labs]{1to8}
    vmulpd zmm2,zmm2,[rsp+F_vb]
    vmovapd zmm3,[rbx+ROW_X]
    vaddpd zmm2,zmm2,zmm3
    vpxorq zmm4,zmm4,zmm4
    vcmppd k1,zmm3,zmm4,1
    vmovapd zmm2{k1},zmm0
    vmovapd [rbx+ROW_L],zmm2
.Lppp_done:
    LEAVE_KERNEL
.size av_exact_ppp,.-av_exact_ppp

.section .rodata
.p2align 3
.Lf3:   .double 3.0
.Lf4:   .double 4.0
.Lf5:   .double 5.0
.Lf7:   .double 7.0
.Lf9:   .double 9.0
.Lf10:  .double 10.0
.Lf6:   .double 6.0
.Lf25:  .double 2.5
.text

.macro D_ZERO b
    vpxorq zmm\b,zmm\b,zmm\b
    D_ZERO1 %(\b+1)
    D_ZERO1 %(\b+2)
    D_ZERO1 %(\b+3)
.endm
.macro D_ZERO1 r
    vpxorq zmm\r,zmm\r,zmm\r
.endm
.macro D_PUT p, ep, v, e, k, op
    \op zmm\p{\k},zmm\p,zmm\v
    vmaxpd zmm29,zmm\ep,\e
    vaddpd zmm\ep{\k},zmm29,zmm31
.endm
.macro D_ADD b, v, e
    vcmppd k1,zmm\v,zmm30,17
    knotb k2,k1
    D_PUT \b, %(\b+1), \v, \e, k2, vaddpd
    D_PUT %(\b+2), %(\b+3), \v, \e, k1, vsubpd
.endm
.macro D_SUB b, v, e
    vcmppd k1,zmm\v,zmm30,17
    knotb k2,k1
    D_PUT \b, %(\b+1), \v, \e, k1, vsubpd
    D_PUT %(\b+2), %(\b+3), \v, \e, k2, vaddpd
.endm
.macro D_JOIN1 a, b
    vaddpd zmm\a,zmm\a,zmm\b
.endm
.macro D_JOIN2 a, b
    vmaxpd zmm\a,zmm\a,zmm\b
    vaddpd zmm\a,zmm\a,zmm31
.endm
.macro D_PLUS b, c
    D_JOIN1 \b, \c
    D_JOIN2 %(\b+1), %(\c+1)
    D_JOIN1 %(\b+2), %(\c+2)
    D_JOIN2 %(\b+3), %(\c+3)
.endm
.macro D_MINUS b, c
    D_JOIN1 \b, %(\c+2)
    D_JOIN2 %(\b+1), %(\c+3)
    D_JOIN1 %(\b+2), \c
    D_JOIN2 %(\b+3), %(\c+1)
.endm
.macro D_MOVE1 a, b
    vmovapd zmm\a,zmm\b
.endm
.macro D_MOVE b, c
    D_MOVE1 \b, \c
    D_MOVE1 %(\b+1), %(\c+1)
    D_MOVE1 %(\b+2), %(\c+2)
    D_MOVE1 %(\b+3), %(\c+3)
.endm
.macro D_PICK o, a, b, k
    vblendmpd zmm\o{\k},zmm\a,zmm\b
.endm
.macro D_TIMES o, in, v, e
    vcmppd k1,zmm\v,zmm30,17
    vandpd zmm29,zmm\v,[rip+.Labs]{1to8}
    D_PICK \o, \in, %(\in+2), k1
    D_PICK %(\o+1), %(\in+1), %(\in+3), k1
    D_PICK %(\o+2), %(\in+2), \in, k1
    D_PICK %(\o+3), %(\in+3), %(\in+1), k1
    D_SCALE1 \o, %(\o+1), \e
    D_SCALE1 %(\o+2), %(\o+3), \e
.endm
.macro D_SCALE1 p, ep, e
    vmulpd zmm\p,zmm\p,zmm29
    vaddpd zmm\ep,zmm\ep,\e
    vaddpd zmm\ep,zmm\ep,zmm31
.endm
.macro D_OVER1 p, ep, v, e
    vdivpd zmm\p,zmm\p,zmm\v
    vaddpd zmm\ep,zmm\ep,\e
    vaddpd zmm\ep,zmm\ep,zmm31
.endm
.macro D_OVER b, v, e
    D_OVER1 \b, %(\b+1), \v, \e
    D_OVER1 %(\b+2), %(\b+3), \v, \e
.endm
.macro D_SWAP1 a, b
    vmovapd zmm29,zmm\a
    vmovapd zmm\a{k1},zmm\b
    vmovapd zmm\b{k1},zmm29
.endm
.macro D_ABS b
    D_ABS1 \b, %(\b+2)
    D_SWAP1 \b, %(\b+2)
    D_SWAP1 %(\b+1), %(\b+3)
.endm
.macro D_ABS1 p, n
    vcmppd k1,zmm\p,zmm\n,17
.endm
.macro D_VALUE v, e, b
    D_VALUE1 \v, \e, \b, %(\b+1), %(\b+2), %(\b+3)
.endm
.macro D_VALUE1 v, e, p, ep, n, en
    vsubpd zmm\v,zmm\p,zmm\n
    vcmppd k1,zmm\n,zmm30,26
    vcmppd k2,zmm\p,zmm30,26
    korb k1,k1,k2
    vmulpd zmm\e,zmm\p,zmm\ep
    vmulpd zmm29,zmm\n,zmm\en
    vaddpd zmm\e,zmm\e,zmm29
    vdivpd zmm\e,zmm\e,zmm\v
    vandpd zmm\e,zmm\e,[rip+.Labs]{1to8}
    vmaxpd zmm\e{k1},zmm\ep,zmm\en
    vaddpd zmm\e,zmm\e,zmm31
.endm
.macro FLAG e, shift
    vcmppd k1,zmm\e,[rip+.Lulps]{1to8},30
    kmovb ecx,k1
    .if \shift
    shl ecx,\shift
    or eax,ecx
    .else
    mov eax,ecx
    .endif
.endm
.macro FINISH_QUICK x, y, l
    D_VALUE 16, 17, \x
    vmovapd [rdi+ROW_X],zmm16
    FLAG 17, 0
    D_VALUE 16, 17, \y
    vmovapd [rdi+ROW_Y],zmm16
    FLAG 17, 8
    D_VALUE 16, 17, \l
    vmovapd [rdi+ROW_L],zmm16
    FLAG 17, 16
.endm
.macro CROSSD o, a, b, c, d
    CROSS \o, \a, \b, \c, \d
    vcvtqq2pd zmm\o,zmm\o
.endm
.macro DOTD o, a, b, c, d
    DOT \o, \a, \b, \c, \d
    vcvtqq2pd zmm\o,zmm\o
.endm
.macro ENTER_QUICK bytes
    push rbp
    mov rbp,rsp
    and rsp,-64
    sub rsp,\bytes
    vbroadcastsd zmm31,[rip+.Lone]
    vpxorq zmm30,zmm30,zmm30
.endm
.macro LEAVE_QUICK
    mov rsp,rbp
    pop rbp
    ret
.endm
.macro NORM2 o, a, b, t
    vmulpd zmm\o,zmm\a,zmm\a
    vmulpd zmm\t,zmm\b,zmm\b
    vaddpd zmm\o,zmm\o,zmm\t
.endm

.globl av_quick_ppp
.hidden av_quick_ppp
.type av_quick_ppp,@function
.p2align 6
av_quick_ppp:
    ENTER_QUICK 0
    vmovdqa64 zmm16,[rdi]
    vmovdqa64 zmm17,[rdi+64]
    vmovdqa64 zmm18,[rdi+2*64]
    vmovdqa64 zmm19,[rdi+3*64]
    vmovdqa64 zmm20,[rdi+4*64]
    vmovdqa64 zmm21,[rdi+5*64]
    vpsubq zmm22,zmm16,zmm18
    vpsubq zmm23,zmm17,zmm19
    vpsubq zmm24,zmm18,zmm20
    vpsubq zmm25,zmm19,zmm21
    CROSSD 26, 22, 23, 24, 25
    vbroadcastsd zmm1,[rip+.Lhalf]
    vdivpd zmm26,zmm1,zmm26
    vpsubq zmm27,zmm16,zmm20
    vpsubq zmm28,zmm17,zmm21
    vpaddq zmm16,zmm16,zmm18
    vpaddq zmm17,zmm17,zmm19
    vpaddq zmm18,zmm18,zmm20
    vpaddq zmm19,zmm19,zmm21
    .irp r,16,17,18,19,22,23,24,25,27,28
    vcvtqq2pd zmm\r,zmm\r
    .endr
    vmulpd zmm16,zmm16,zmm22
    vmulpd zmm17,zmm17,zmm23
    vmulpd zmm18,zmm18,zmm24
    vmulpd zmm19,zmm19,zmm25
    D_ZERO 0
    D_ZERO 4
    vmulpd zmm20,zmm16,zmm25
    D_ADD 0, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm17,zmm25
    D_ADD 0, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm18,zmm23
    D_SUB 0, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm19,zmm23
    D_SUB 0, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm18,zmm22
    D_ADD 4, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm19,zmm22
    D_ADD 4, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm16,zmm24
    D_SUB 4, 20, [rip+.Ltwo]{1to8}
    vmulpd zmm20,zmm17,zmm24
    D_SUB 4, 20, [rip+.Ltwo]{1to8}
    NORM2 20, 22, 23, 21
    NORM2 18, 24, 25, 21
    NORM2 19, 27, 28, 21
    vmulpd zmm20,zmm20,zmm18
    vmulpd zmm20,zmm20,zmm19
    vsqrtpd zmm20,zmm20
    D_MOVE 12, 0
    D_SUB 12, 20, [rip+.Lf5]{1to8}
    FINISH_QUICK 0, 4, 12
    .irp o,ROW_X,ROW_Y,ROW_L
    vmulpd zmm16,zmm26,[rdi+\o]
    vmovapd [rdi+\o],zmm16
    .endr
    LEAVE_QUICK
.size av_quick_ppp,.-av_quick_ppp

.globl av_quick_sss
.hidden av_quick_sss
.type av_quick_sss,@function
.p2align 6
av_quick_sss:
    ENTER_QUICK 9*64
    .irp n,0,1,2
    vmovdqa64 zmm16,[rdi+(4*\n)*64]
    vmovdqa64 zmm17,[rdi+(4*\n+1)*64]
    vmovdqa64 zmm18,[rdi+(4*\n+2)*64]
    vmovdqa64 zmm19,[rdi+(4*\n+3)*64]
    CROSSD 20, 16, 17, 18, 19
    vmovapd [rsp+\n*64],zmm20
    vpsubq zmm18,zmm18,zmm16
    vpsubq zmm19,zmm19,zmm17
    vmovdqa64 [rsp+(3+2*\n)*64],zmm18
    vmovdqa64 [rsp+(4+2*\n)*64],zmm19
    .endr
    vmovdqa64 zmm16,[rsp+3*64]
    vmovdqa64 zmm17,[rsp+4*64]
    vmovdqa64 zmm18,[rsp+5*64]
    vmovdqa64 zmm19,[rsp+6*64]
    vmovdqa64 zmm20,[rsp+7*64]
    vmovdqa64 zmm21,[rsp+8*64]
    CROSSD 22, 16, 17, 18, 19
    CROSSD 23, 18, 19, 20, 21
    CROSSD 24, 20, 21, 16, 17
    .irp r,16,17,18,19,20,21
    vcvtqq2pd zmm\r,zmm\r
    .endr
    NORM2 25, 16, 17, 28
    NORM2 26, 18, 19, 28
    NORM2 27, 20, 21, 28
    vsqrtpd zmm25,zmm25
    vsqrtpd zmm26,zmm26
    vsqrtpd zmm27,zmm27
    D_ZERO 8
    vmulpd zmm28,zmm22,zmm27
    D_ADD 8, 28, [rip+.Lf4]{1to8}
    vmulpd zmm28,zmm23,zmm25
    D_ADD 8, 28, [rip+.Lf4]{1to8}
    vmulpd zmm28,zmm24,zmm26
    D_ADD 8, 28, [rip+.Lf4]{1to8}
    D_ZERO 12
    vmulpd zmm28,zmm22,[rsp+2*64]
    D_SUB 12, 28, [rip+.Lf3]{1to8}
    vmulpd zmm28,zmm23,[rsp]
    D_SUB 12, 28, [rip+.Lf3]{1to8}
    vmulpd zmm28,zmm24,[rsp+64]
    D_SUB 12, 28, [rip+.Lf3]{1to8}
    D_ZERO 0
    D_ZERO 4
    .macro SSS_SUM b, l0, l1, l2
    vmulpd zmm28,zmm\l0,[rsp+64]
    vmulpd zmm28,zmm28,zmm27
    D_ADD \b, 28, [rip+.Lf5]{1to8}
    vmulpd zmm28,zmm\l1,[rsp]
    vmulpd zmm28,zmm28,zmm27
    D_SUB \b, 28, [rip+.Lf5]{1to8}
    vmulpd zmm28,zmm\l1,[rsp+2*64]
    vmulpd zmm28,zmm28,zmm25
    D_ADD \b, 28, [rip+.Lf5]{1to8}
    vmulpd zmm28,zmm\l2,[rsp+64]
    vmulpd zmm28,zmm28,zmm25
    D_SUB \b, 28, [rip+.Lf5]{1to8}
    vmulpd zmm28,zmm\l2,[rsp]
    vmulpd zmm28,zmm28,zmm26
    D_ADD \b, 28, [rip+.Lf5]{1to8}
    vmulpd zmm28,zmm\l0,[rsp+2*64]
    vmulpd zmm28,zmm28,zmm26
    D_SUB \b, 28, [rip+.Lf5]{1to8}
    .endm
    SSS_SUM 0, 16, 18, 20
    SSS_SUM 4, 17, 19, 21
    D_PLUS 12, 0
    D_VALUE 18, 19, 8
    .macro SSS_OUT b, row, shift
    D_VALUE 16, 17, \b
    vdivpd zmm16,zmm16,zmm18
    vaddpd zmm17,zmm17,zmm19
    vaddpd zmm17,zmm17,zmm31
    vmovapd [rdi+\row],zmm16
    FLAG 17, \shift
    .endm
    SSS_OUT 0, ROW_X, 0
    SSS_OUT 4, ROW_Y, 8
    SSS_OUT 12, ROW_L, 16
    LEAVE_QUICK
.size av_quick_sss,.-av_quick_sss

.globl av_quick_pps
.hidden av_quick_pps
.type av_quick_pps,@function
.p2align 6
av_quick_pps:
    ENTER_QUICK 8*64
    vmovdqa64 zmm16,[rdi]
    vmovdqa64 zmm17,[rdi+64]
    vmovdqa64 zmm18,[rdi+2*64]
    vmovdqa64 zmm19,[rdi+3*64]
    vmovdqa64 zmm24,[rdi+6*64]
    vmovdqa64 zmm25,[rdi+7*64]
    vmovdqa64 zmm26,[rdi+4*64]
    vmovdqa64 zmm27,[rdi+5*64]
    vpsubq zmm20,zmm25,zmm27
    vpsubq zmm21,zmm26,zmm24
    vpsubq zmm22,zmm19,zmm17
    vpsubq zmm23,zmm16,zmm18
    vcvtqq2pd zmm26,zmm26
    vcvtqq2pd zmm27,zmm27
    vpaddq zmm1,zmm16,zmm18
    vpaddq zmm2,zmm17,zmm19
    vcvtqq2pd zmm1,zmm1
    vcvtqq2pd zmm2,zmm2
    vmulpd zmm1,zmm1,[rip+.Lhalf]{1to8}
    vmulpd zmm2,zmm2,[rip+.Lhalf]{1to8}
    vmovapd [rsp],zmm1
    vmovapd [rsp+64],zmm2
    DOTD 12, 20, 21, 22, 23
    CROSSD 13, 22, 23, 20, 21
    vpsubq zmm16,zmm16,zmm24
    vpsubq zmm17,zmm17,zmm25
    vpsubq zmm18,zmm18,zmm24
    vpsubq zmm19,zmm19,zmm25
    DOTD 14, 20, 21, 16, 17
    DOTD 15, 20, 21, 18, 19
    .irp r,20,21,22,23
    vcvtqq2pd zmm\r,zmm\r
    .endr
    NORM2 28, 20, 21, 29
    vsqrtpd zmm28,zmm28
    vdivpd zmm28,zmm31,zmm28
    vmovapd [rsp+2*64],zmm28
    vmulpd zmm26,zmm26,zmm20
    vmulpd zmm27,zmm27,zmm21
    vcmppd k3,zmm13,zmm30,0
    vmulpd zmm16,zmm13,zmm13
    vmulpd zmm17,zmm12,zmm12
    vaddpd zmm17,zmm17,zmm16
    vmulpd zmm17,zmm17,zmm14
    vmulpd zmm17,zmm17,zmm15
    vsqrtpd zmm17,zmm17
    vdivpd zmm17,zmm17,zmm16
    vmovdqa64 zmm0,[rdi+ROW_FLIP]
    vpmovq2m k4,zmm0
    vmovapd zmm8,zmm17
    vmovapd zmm8{k4},zmm30
    vmovapd zmm10{k4}{z},zmm17
    vbroadcastsd zmm18,[rip+.Lf10]
    vmovapd zmm9,zmm18
    vmovapd zmm9{k4},zmm30
    vmovapd zmm11{k4}{z},zmm18
    vaddpd zmm16,zmm14,zmm15
    vsubpd zmm17,zmm14,zmm15
    vdivpd zmm17,zmm17,zmm16
    vandpd zmm17,zmm17,[rip+.Labs]{1to8}
    vcmppd k1,zmm14,zmm30,21
    vcmppd k1{k1},zmm15,zmm30,21
    vcmppd k2,zmm14,zmm30,26
    vcmppd k2{k2},zmm15,zmm30,26
    korb k1,k1,k2
    vmovapd zmm17{k1},zmm31
    vaddpd zmm17,zmm17,zmm31
    vaddpd zmm17,zmm17,zmm31
    vaddpd zmm17,zmm17,zmm31
    vaddpd zmm17,zmm17,[rip+.Lf4]{1to8}
    vaddpd zmm17,zmm17,zmm31
    vmulpd zmm16,zmm16,zmm12
    vaddpd zmm18,zmm13,zmm13
    vmulpd zmm18,zmm18,zmm13
    vdivpd zmm16,zmm16,zmm18
    D_ADD 8, 16, zmm17
    kortestb k3,k3
    jz 1f
    D_ZERO 0
    vmulpd zmm16,zmm14,[rip+.Leight]{1to8}
    vdivpd zmm16,zmm12,zmm16
    D_ADD 0, 16, [rip+.Lf4]{1to8}
    vaddpd zmm16,zmm12,zmm12
    vdivpd zmm16,zmm14,zmm16
    D_SUB 0, 16, [rip+.Lf4]{1to8}
    vmovapd zmm8{k3},zmm0
    vmovapd zmm9{k3},zmm1
    vmovapd zmm10{k3},zmm2
    vmovapd zmm11{k3},zmm3
1:  D_ZERO 0
    vmovapd zmm16,[rsp]
    D_ADD 0, 16, zmm30
    D_TIMES 12, 8, 22, zmm30
    D_PLUS 0, 12
    D_ZERO 4
    vmovapd zmm16,[rsp+64]
    D_ADD 4, 16, zmm30
    D_TIMES 12, 8, 23, zmm30
    D_PLUS 4, 12
    D_ZERO 8
    D_SUB 8, 26, zmm31
    D_SUB 8, 27, zmm31
    D_TIMES 12, 0, 20, zmm30
    D_PLUS 8, 12
    D_TIMES 12, 4, 21, zmm30
    D_PLUS 8, 12
    D_ABS 8
    vmovapd zmm29,[rsp+2*64]
    D_SCALE1 8, 9, [rip+.Lf3]{1to8}
    D_SCALE1 10, 11, [rip+.Lf3]{1to8}
    D_PLUS 8, 0
    FINISH_QUICK 0, 4, 8
    LEAVE_QUICK
.size av_quick_pps,.-av_quick_pps

.globl av_quick_pss
.hidden av_quick_pss
.type av_quick_pss,@function
.p2align 6
av_quick_pss:
    ENTER_QUICK 24*64
    vmovdqa64 zmm24,[rdi+2*64]
    vmovdqa64 zmm25,[rdi+3*64]
    vmovdqa64 zmm26,[rdi+8*64]
    vmovdqa64 zmm27,[rdi+9*64]
    vpsubq zmm20,zmm24,[rdi+4*64]
    vpsubq zmm21,zmm25,[rdi+5*64]
    vpsubq zmm22,zmm26,[rdi+6*64]
    vpsubq zmm23,zmm27,[rdi+7*64]
    vmovdqa64 zmm28,[rdi]
    vmovdqa64 zmm19,[rdi+64]
    CROSS 18, 21, 20, 23, 22
    vptestnmq k3,zmm18,zmm18
    vcvtqq2pd zmm18,zmm18
    vmovapd [rsp],zmm18
    kmovb edx,k3
    vmovdqa64 zmm0,[rdi+ROW_FLIP]
    vpmovq2m k4,zmm0
    cmp edx,255
    je .Lquick_parallel
    DOTD 17, 20, 21, 22, 23
    vpsubq zmm12,zmm24,zmm28
    vpsubq zmm13,zmm25,zmm19
    CROSSD 14, 21, 20, 13, 12
    vpsubq zmm12,zmm26,zmm28
    vpsubq zmm13,zmm27,zmm19
    CROSSD 15, 22, 23, 12, 13
    CROSSD 12, 21, 20, 25, 24
    CROSSD 13, 22, 23, 26, 27
    DOTD 1, 22, 23, 28, 19
    vmovapd [rsp+64],zmm1
    DOTD 1, 20, 21, 28, 19
    vmovapd [rsp+2*64],zmm1
    .irp r,20,21,22,23
    vcvtqq2pd zmm\r,zmm\r
    .endr
    NORM2 24, 20, 21, 29
    vsqrtpd zmm24,zmm24
    NORM2 25, 22, 23, 29
    vsqrtpd zmm25,zmm25
    vmulpd zmm16,zmm24,zmm25
    vcmppd k1,zmm17,zmm30,17
    vaddpd zmm19,zmm17,zmm16
    vsubpd zmm16,zmm16,zmm17
    vmulpd zmm17,zmm18,zmm18
    vdivpd zmm19{k1},zmm17,zmm16
    vbroadcastsd zmm16,[rip+.Lf6]
    vbroadcastsd zmm16{k1},[rip+.Lf10]
    vaddpd zmm17,zmm19,zmm19
    vmulpd zmm17,zmm17,zmm14
    vmulpd zmm17,zmm17,zmm15
    vsqrtpd zmm17,zmm17
    vmovapd [rsp+3*64],zmm17
    vaddpd zmm17,zmm16,[rip+.Lf5]{1to8}
    vmulpd zmm17,zmm17,[rip+.Lhalf]{1to8}
    vaddpd zmm17,zmm17,zmm31
    vmovapd [rsp+4*64],zmm17
    vmulpd zmm19,zmm19,zmm19
    vmovapd [rsp+5*64],zmm19
    vaddpd zmm16,zmm16,zmm16
    vaddpd zmm16,zmm16,zmm31
    vmovapd [rsp+6*64],zmm16
    vdivpd zmm14,zmm31,zmm18
    vmulpd zmm15,zmm22,zmm12
    vmulpd zmm15,zmm15,zmm14
    D_ZERO 0
    D_ADD 0, 15, [rip+.Lf5]{1to8}
    vmulpd zmm15,zmm20,zmm13
    vmulpd zmm15,zmm15,zmm14
    D_ADD 0, 15, [rip+.Lf5]{1to8}
    vmulpd zmm15,zmm21,zmm13
    vmulpd zmm15,zmm15,zmm14
    D_ZERO 4
    D_ADD 4, 15, [rip+.Lf5]{1to8}
    vmulpd zmm15,zmm23,zmm12
    vmulpd zmm15,zmm15,zmm14
    D_ADD 4, 15, [rip+.Lf5]{1to8}
    vmulpd zmm26,zmm20,zmm25
    vmulpd zmm27,zmm22,zmm24
    vmulpd zmm28,zmm21,zmm25
    vmulpd zmm23,zmm23,zmm24
    D_ZERO 8
    .irp z,26,27
    D_TIMES 12, 0, \z, [rip+.Lf3]{1to8}
    D_PLUS 8, 12
    .endr
    .irp z,28,23
    D_TIMES 12, 4, \z, [rip+.Lf3]{1to8}
    D_PLUS 8, 12
    .endr
    vmulpd zmm16,zmm24,[rsp+64]
    D_SUB 8, 16, [rip+.Lf4]{1to8}
    vmulpd zmm16,zmm25,[rsp+2*64]
    D_SUB 8, 16, [rip+.Lf4]{1to8}
    vmovapd zmm16,zmm8
    vmovapd zmm17,zmm9
    vmovapd zmm8,zmm10
    vaddpd zmm9,zmm11,zmm31
    vmovapd zmm10,zmm16
    vaddpd zmm11,zmm17,zmm31
    vmovapd zmm16,[rsp+3*64]
    vmovapd zmm17,[rsp+4*64]
    knotb k5,k4
    D_PUT 8, 9, 16, zmm17, k4, vaddpd
    D_PUT 10, 11, 16, zmm17, k5, vaddpd
    vmovapd zmm16,[rsp+5*64]
    vmovapd zmm17,[rsp+6*64]
    D_OVER 8, 16, zmm17
    .irp z,26,27
    D_TIMES 12, 8, \z, [rip+.Lf3]{1to8}
    D_PLUS 0, 12
    .endr
    .irp z,28,23
    D_TIMES 12, 8, \z, [rip+.Lf3]{1to8}
    D_PLUS 4, 12
    .endr
    D_ABS 8
    vandpd zmm29,zmm18,[rip+.Labs]{1to8}
    D_SCALE1 8, 9, zmm31
    D_SCALE1 10, 11, zmm31
    D_PLUS 8, 0
    FINISH_QUICK 0, 4, 8
    test edx,edx
    jz .Lquick_pss_done
    mov [rsp],eax
    vmovdqa64 zmm24,[rdi+2*64]
    vmovdqa64 zmm25,[rdi+3*64]
    vmovdqa64 zmm28,[rdi]
    vmovdqa64 zmm19,[rdi+64]
    vpsubq zmm20,zmm24,[rdi+4*64]
    vpsubq zmm21,zmm25,[rdi+5*64]
    .irp o,0,1,2
    vmovapd zmm0,[rdi+(13+\o)*64]
    vmovapd [rsp+(1+\o)*64],zmm0
    .endr
.Lquick_parallel:
    vmovdqa64 zmm24,[rdi+4*64]
    vmovdqa64 zmm25,[rdi+5*64]
    vmovdqa64 zmm26,[rdi+6*64]
    vmovdqa64 zmm27,[rdi+7*64]
    vpsubq zmm12,zmm26,zmm24
    vpsubq zmm13,zmm27,zmm25
    CROSSD 18, 21, 20, 13, 12
    vandpd zmm18,zmm18,[rip+.Labs]{1to8}
    vpsubq zmm12,zmm28,zmm24
    vpsubq zmm13,zmm19,zmm25
    CROSSD 15, 20, 21, 12, 13
    vpsubq zmm12,zmm28,zmm26
    vpsubq zmm13,zmm19,zmm27
    CROSSD 16, 21, 20, 13, 12
    vmulpd zmm15,zmm15,zmm16
    vsqrtpd zmm15,zmm15
    vpaddq zmm24,zmm24,zmm26
    vpaddq zmm25,zmm25,zmm27
    .irp r,19,20,21,24,25,28
    vcvtqq2pd zmm\r,zmm\r
    .endr
    vmulpd zmm24,zmm24,[rip+.Lhalf]{1to8}
    vmulpd zmm25,zmm25,[rip+.Lhalf]{1to8}
    NORM2 22, 20, 21, 29
    vsubpd zmm16,zmm24,zmm28
    vmulpd zmm16,zmm16,zmm20
    D_ZERO 8
    D_SUB 8, 16, zmm31
    vsubpd zmm16,zmm25,zmm19
    vmulpd zmm16,zmm16,zmm21
    D_SUB 8, 16, zmm31
    knotb k5,k4
    D_PUT 8, 9, 15, [rip+.Lf25]{1to8}, k4, vaddpd
    D_PUT 10, 11, 15, [rip+.Lf25]{1to8}, k5, vaddpd
    D_OVER 8, 22, [rip+.Ltwo]{1to8}
    D_ZERO 0
    D_ADD 0, 24, zmm30
    D_TIMES 12, 8, 20, zmm30
    D_PLUS 0, 12
    D_ZERO 4
    D_ADD 4, 25, zmm30
    D_TIMES 12, 8, 21, zmm30
    D_PLUS 4, 12
    D_MOVE 8, 0
    vmulpd zmm18,zmm18,[rip+.Lhalf]{1to8}
    vsqrtpd zmm22,zmm22
    vdivpd zmm18,zmm18,zmm22
    vaddpd zmm8,zmm8,zmm18
    vmaxpd zmm9,zmm9,[rip+.Lf5]{1to8}
    vaddpd zmm9,zmm9,zmm31
    FINISH_QUICK 0, 4, 8
    cmp edx,255
    je .Lquick_pss_done
    kmovb k3,edx
    .irp o,0,1,2
    vmovapd zmm0,[rdi+(13+\o)*64]
    vmovapd zmm1,[rsp+(1+\o)*64]
    vmovapd zmm1{k3},zmm0
    vmovapd [rdi+(13+\o)*64],zmm1
    .endr
    imul edx,edx,0x10101
    and eax,edx
    not edx
    and edx,[rsp]
    or eax,edx
.Lquick_pss_done:
    LEAVE_QUICK
.size av_quick_pss,.-av_quick_pss

.set S_X,0
.set S_Y,4
.set S_DX,8
.set S_DY,12
.set S_NX,16
.set S_NY,24
.set S_INV,32
.set S_K0,40
.set S_LOW,56
.set S_HIGH,60
.set N_LEFT,0
.set N_RIGHT,4
.set N_PREV,8
.set N_NEXT,12
.set N_EDGE,16
.set N_CHAIN,20
.set N_EVENT,24
.set E_A,0
.set E_B,4
.set E_C,8
.set E_NODE,12
.set E_SHAPE,16
.set E_INDEX,17
.set E_STATE,19
.set E_WALL,20
.set E_X,24
.set E_Y,32
.set E_LOWER,40
.set C_SITES,0
.set C_NODES,8
.set C_EVENTS,16
.set C_KEYS,24
.set C_GROUPS,32
.set C_NODEY,40
.set C_HALF,48
.set C_VERTEX,56
.set C_XY,64
.set C_LISTS,72
.set C_ENDS,104
.set C_TIES,136
.set C_HEAP,144
.set C_SITE_HI,152
.set C_SITE_LO,160
.set C_SITE_COUNT,168
.set C_NEXT,172
.set C_FREE,176
.set C_SLOTS,180
.set C_STRICT,184
.set C_TROUBLE,188
.set C_GROUP_VECTORS,192
.set C_HEAP_SIZE,196
.set C_EVENT_FREE,200
.set C_EVENT_COUNT,204
.set C_T0,208
.set C_T1,212
.set C_T2,216
.set C_T3,220
.set C_T4,224
.set C_VERTEX_COUNT,228
.set C_HALF_COUNT,232
.set C_ONE,240
.set C_T5,256
.set C_T6,260
.set C_T7,264
.set C_T8,268

.set KEY_SHIFT,24
.set BIG,16
.set C_SUPER,424
.set TIE_SPAN,9<<24
.set TROUBLE_CROOKED,1
.set TROUBLE_REFUSED,2
.set TROUBLE_TIE,4

.section .rodata
.p2align 6
.Lempty:        .quad 0x7fffffffffffffff
.Lkey_scale:    .double 128.0
.Lkey_high:     .double 274877906944.0
.Lkey_low:      .double -274877906944.0
.Llimit:        .double 1.269e11
.Lfar:          .double 4294967296.0
.Lfar_slack:    .double 3.2e-14
.Lwider:        .double 2.4e14
.Lupright_near: .double 0.0078125
.Lsure:         .double 1e-6
.Lyfree:        .long 0x60000000
.p2align 4
.Lflips:        .quad 0,0,0x8000000000000000,0,0,0x8000000000000000,0x8000000000000000,0x8000000000000000
.Lmask_ends:    .quad -1,0,0,-1
.p2align 3
.Lkinds:
    .irp k,0,1,2,3,4,5,6,7
    .long .Lshape\k-.Lkinds
    .endr
.text

.macro SITE reg
    and r\reg\()d,-4
    shl r\reg,4
    add r\reg,r12
.endm
.macro SITE_OF out, ref
    mov r\out\()d,\ref
    and r\out\()d,-4
    shl r\out,4
    add r\out,r12
.endm

.macro SMALLEST reg, t
    vextracti64x4 ymm\t,zmm\reg,1
    vpminsq ymm\reg,ymm\reg,ymm\t
    vextracti128 xmm\t,ymm\reg,1
    vpminsq xmm\reg,xmm\reg,xmm\t
    vpshufd xmm\t,xmm\reg,0xee
    vpminsq xmm\reg,xmm\reg,xmm\t
.endm

.macro SET_KEY
    LOCAL big, back
    mov edx,ecx
    mov r8d,ecx
    and edx,-8
    and r8d,7
    mov r9d,1
    shlx r9d,r9d,r8d
    kmovb k1,r9d
    vmovdqa64 zmm1,[r15+rdx*8]
    vpbroadcastq zmm1{k1},rax
    vmovdqa64 [r15+rdx*8],zmm1
    SMALLEST 1, 2
    mov edx,ecx
    mov r8d,ecx
    shr edx,3
    shr r8d,3
    and edx,-8
    and r8d,7
    mov r9d,1
    shlx r9d,r9d,r8d
    kmovb k1,r9d
    vmovdqa64 zmm2,[rbp+rdx*8]
    vpbroadcastq zmm2{k1},xmm1
    vmovdqa64 [rbp+rdx*8],zmm2
    cmp dword ptr [rbx+C_GROUP_VECTORS],BIG
    ja big
back:
    .pushsection .text.wide,"ax",@progbits
big:
    SMALLEST 2, 1
    mov edx,ecx
    shr edx,6
    mov r8,[rbx+C_SUPER]
    vmovq [r8+rdx*8],xmm2
    jmp back
    .popsection
.endm

.macro TOP_KEY
    LOCAL wide, done, one, two
    vmovdqa64 zmm1,[rbp]
    mov edx,[rbx+C_GROUP_VECTORS]
    dec edx
    jnz wide
done:
    SMALLEST 1, 2
    vmovq rax,xmm1
    .pushsection .text.wide,"ax",@progbits
wide:
    cmp edx,BIG
    jae two
one:
    mov r8d,edx
    shl r8,6
    vpminsq zmm1,zmm1,[rbp+r8]
    dec edx
    jnz one
    jmp done
two:
    mov r8,[rbx+C_SUPER]
    add edx,8
    shr edx,3
    vmovdqa64 zmm1,[r8]
    dec edx
    jz done
    shl rdx,6
1:  vpminsq zmm1,zmm1,[r8+rdx]
    sub rdx,64
    jnz 1b
    jmp done
    .popsection
.endm

.p2align 6
.Lactivate:
    mov eax,ecx
    shl rax,6
    lea r11,[r14+rax]
    cmp dword ptr [rbx+C_STRICT],0
    jne .Lactivate_strict
.Lactivate_go:
    lea eax,[r8*4]
    and eax,8
    mov edx,r9d
    and edx,2
    add edx,edx
    or eax,edx
    mov edx,r10d
    and edx,2
    or eax,edx
    shr eax,1
    lea rdx,[rip+.Lkinds]
    movsxd rax,dword ptr [rdx+rax*4]
    add rax,rdx
    jmp rax

.Lactivate_strict:
    mov eax,ecx
    shl rax,5
    mov edx,[r13+rax+N_EVENT]
    mov dword ptr [r13+rax+N_EVENT],-1
    mov eax,[rbx+C_EVENT_FREE]
    shl rax,6
    lea r11,[r14+rax]
    cmp edx,-1
    je .Lactivate_go
    shl rdx,6
    or byte ptr [r14+rdx+E_STATE],8
    jmp .Lactivate_go

.p2align 5
.Lcommit:
    vmulsd xmm0,xmm0,[rip+.Lkey_scale]
    vminsd xmm0,xmm0,[rip+.Lkey_high]
    vmaxsd xmm0,xmm0,[rip+.Lkey_low]
    vcvttsd2si rax,xmm0
    shl rax,KEY_SHIFT
    cmp dword ptr [rbx+C_STRICT],0
    jne .Lpush
    or rax,rcx
.Lcommit_key:
    SET_KEY
    ret
.p2align 4
.Lreject:
    cmp dword ptr [rbx+C_STRICT],0
    jne 1f
    mov rax,[rip+.Lempty]
    jmp .Lcommit_key
1:  ret

.macro EVENT_HEAD a, b, c, meta
    mov [r11+E_A],r\a\()d
    mov [r11+E_B],r\b\()d
    mov [r11+E_C],r\c\()d
    mov [r11+E_NODE],ecx
    mov dword ptr [r11+E_SHAPE],\meta
.endm

.macro ACCEPT
    vandpd xmm4,xmm0,[rip+.Labs]{1to2}
    vaddsd xmm4,xmm4,xmm3
    vucomisd xmm4,[rip+.Llimit]
    ja .Lmaybe_far
    jp .Lvague
.endm

.macro SITE_FLIPS
    mov [rbx+C_T4],ecx
    lea rcx,[rip+.Lflips]
    vmovapd xmm12,[rcx+rax]
    vmovapd xmm13,[rcx+rdx]
    mov ecx,[rbx+C_T4]
.endm
.macro SECOND_LOAD n, reg
    movsxd rax,dword ptr [r\reg+S_DX]
    movsxd rdx,dword ptr [r\reg+S_DY]
    test byte ptr [r11+4*\n],1
    jz 8f
    neg rax
    neg rdx
8:  mov [rsp+16*\n],rax
    mov [rsp+16*\n+8],rdx
    imul rax,rax
    imul rdx,rdx
    add rax,rdx
    mov [rsp+72],rax
    fild qword ptr [rsp+72]
    fsqrt
.endm

.macro SHAPE_PSS v, P, L, M, index
.p2align 6
.Lshape\v:
    mov eax,r\L\()d
    mov edx,r\M\()d
    xor eax,edx
    cmp eax,4
    jb .Lreject
    EVENT_HEAD \P, \L, \M, %(2+\index*256)
    and edx,1
    mov eax,r\L\()d
    and eax,1
    lea eax,[rax+rdx*2]
    .if \index==2
    cmp eax,2
    je .Lreject
    .endif
    shl eax,4
    SITE \P
    SITE \L
    SITE \M
    vmovdqa xmm0,[r\L]
    vinserti128 ymm0,ymm0,[r\M],1
    vpbroadcastq ymm1,[r\P]
    vpsubd ymm1,ymm1,ymm0
    .if \index==2
    cmp eax,16
    je 1f
    vmovdqa xmm5,[r\M]
    vpshufd xmm3,xmm0,0xee
    vpshufd xmm5,xmm5,0xee
    vextracti128 xmm4,ymm1,1
    test eax,eax
    jz 2f
    vpsubd xmm3,xmm1,xmm3
    vpxor xmm5,xmm5,xmm5
    jmp 3f
2:  vmovdqa xmm3,xmm1
3:  vpsubd xmm5,xmm5,xmm4
    vpshufd xmm3,xmm3,0x50
    vpshufd xmm5,xmm5,0x01
    vpmuldq xmm3,xmm3,xmm5
    vpshufd xmm5,xmm3,0xee
    vpsubq xmm3,xmm3,xmm5
    vmovq rdx,xmm3
    test rdx,rdx
    jns .Lreject
1:
    .endif
    vpshufd ymm2,ymm0,0xaf
    vpshufd ymm1,ymm1,0x50
    vpmuldq ymm1,ymm1,ymm2
    vpshufd ymm3,ymm1,0xee
    vpsubq ymm1,ymm1,ymm3
    vextracti128 xmm4,ymm1,1
    vpunpcklqdq xmm1,xmm1,xmm4
    vptest xmm1,xmm1
    jz .Lcorner\v
    vmovdqa xmm5,[r\M]
    vpshufd xmm6,xmm0,0xfa
    vpshufd xmm7,xmm5,0xaf
    vpshufd xmm8,xmm5,0xfa
    vpmuldq xmm7,xmm6,xmm7
    vpmuldq xmm8,xmm6,xmm8
    vpunpcklqdq xmm9,xmm7,xmm8
    vpunpckhqdq xmm10,xmm7,xmm8
    vpsubq xmm11,xmm9,xmm10
    vpaddq xmm9,xmm9,xmm10
    vpblendd xmm9,xmm9,xmm11,3
    vcvtqq2pd xmm9,xmm9
    vcvtqq2pd xmm1,xmm1
    lea rdx,[rip+.Lflips]
    vmovapd xmm12,[rdx+rax]
    vmovsd xmm2,[r\L+S_INV]
    vmovhpd xmm2,xmm2,[r\M+S_INV]
    vxorpd xmm2,xmm2,xmm12
    vmulpd xmm1,xmm1,xmm2
    vpermilpd xmm3,xmm2,1
    vmulsd xmm3,xmm3,xmm2
    vmovddup xmm3,xmm3
    vmulpd xmm9,xmm9,xmm3
    vpxor xmm15,xmm15,xmm15
    vcmppd k1,xmm1,xmm15,1
    ktestb k1,k1
    jnz .Lvague
    vpermilpd xmm4,xmm1,1
    vaddsd xmm5,xmm1,xmm4
    vsubsd xmm6,xmm1,xmm4
    vmulsd xmm7,xmm1,xmm4
    vaddsd xmm7,xmm7,xmm7
    vucomisd xmm9,xmm15
    je .Llevel\v
    vpermilpd xmm10,xmm9,1
    vmovddup xmm14,[rip+.Lone]
    vsubsd xmm11,xmm14,xmm10
    vunpcklpd xmm11,xmm9,xmm11
    vdivpd xmm11,xmm14,xmm11
    vpermilpd xmm13,xmm11,1
    vcmpsd k1,xmm10,xmm15,30
    vaddsd xmm2,xmm14,xmm10
    vmulsd xmm3,xmm11,xmm11
    vmulsd xmm13{k1},xmm2,xmm3
    vmulsd xmm3,xmm9,xmm9
    vmulsd xmm3,xmm3,xmm13
    vmovsd xmm3{k1},xmm3,xmm2
    vmulsd xmm3,xmm3,xmm7
    vsqrtsd xmm3,xmm3,xmm3
    vaddsd xmm3,xmm3,xmm5
    .if \index==2
    vcmpsd k2,xmm9,xmm15,17
    .else
    vcmpsd k2,xmm9,xmm15,30
    .endif
    vmulsd xmm6,xmm6,xmm6
    vfmadd213sd xmm6,xmm13,xmm7
    vmulsd xmm6{k2},xmm3,xmm13
    vmovsd xmm3{k2},xmm3,xmm14
    vdivsd xmm6,xmm6,xmm3
    vmovddup xmm7,xmm6
    vsubpd xmm7,xmm7,xmm1
    vmovsd xmm8,[r\M+S_NY]
    vmovhpd xmm8,xmm8,[r\L+S_NY]
    vpermilpd xmm13,xmm12,1
    vxorpd xmm8,xmm8,xmm13
    vmulpd xmm8,xmm8,xmm7
    vpermilpd xmm10,xmm8,1
    vsubsd xmm8,xmm8,xmm10
    vfmadd213sd xmm8,xmm11,xmm6
    vcvtdq2pd xmm2,[r\P]
    vaddsd xmm0,xmm2,xmm8
    vandpd xmm3,xmm11,[rip+.Labs]{1to2}
    vaddsd xmm3,xmm3,xmm14
    vaddsd xmm4,xmm5,xmm6
    vmulsd xmm3,xmm3,xmm4
    ACCEPT
    cmp dword ptr [r\L+S_DX],0
    je .Lupright\v
    cmp dword ptr [r\M+S_DX],0
    jne .Lcommit
.Lupright\v:
    vmovsd xmm9,[r\M+S_NX]
    vmovhpd xmm9,xmm9,[r\L+S_NX]
    vxorpd xmm9,xmm9,xmm13
    vmulpd xmm9,xmm9,xmm7
    vpermilpd xmm10,xmm9,1
    vsubsd xmm9,xmm10,xmm9
    vpermilpd xmm2,xmm2,1
    vfmadd213sd xmm9,xmm11,xmm2
    vmovapd xmm1,xmm9
    jmp .Lupright
.p2align 4
.Llevel\v:
    vpermilpd xmm10,xmm9,1
    vucomisd xmm10,xmm15
    ja .Lvague
    vmulsd xmm6,xmm5,[rip+.Lhalf]
    vmulsd xmm7,xmm7,[rip+.Lhalf]
    vsqrtsd xmm7,xmm7,xmm7
    .if \index!=2
    vxorpd xmm7,xmm7,[rip+.Lsign]{1to2}
    .endif
    vsubsd xmm8,xmm6,xmm1
    vmovupd xmm9,[r\L+S_NX]
    vmovddup xmm10,[rdx+rax]
    vxorpd xmm9,xmm9,xmm10
    vpermilpd xmm10,xmm9,1
    vmulsd xmm11,xmm8,xmm9
    vfmadd231sd xmm11,xmm7,xmm10
    vaddsd xmm11,xmm11,xmm6
    vcvtdq2pd xmm2,[r\P]
    vaddsd xmm0,xmm2,xmm11
    vmulsd xmm1,xmm8,xmm10
    vfnmadd231sd xmm1,xmm7,xmm9
    vpermilpd xmm2,xmm2,1
    vaddsd xmm1,xmm1,xmm2
    vaddsd xmm3,xmm5,xmm6
    ACCEPT
    cmp dword ptr [r\L+S_DX],0
    je .Lupright
    cmp dword ptr [r\M+S_DX],0
    je .Lupright
    jmp .Lcommit
.p2align 4
.Lcorner\v:
    mov dword ptr [r11+E_SHAPE],(2+\index*256+0x4000000)
    mov eax,[r\P+S_X]
    mov [r11+E_WALL],eax
    vcvtdq2pd xmm0,[r\P]
    vpermilpd xmm1,xmm0,1
    cmp dword ptr [r\L+S_DX],0
    je .Lupright
    cmp dword ptr [r\M+S_DX],0
    je .Lupright
    jmp .Lcommit
.endm

.macro SHAPE_PPS v, P, Q, L, index
.p2align 6
.Lshape\v:
    EVENT_HEAD \P, \Q, \L, %(1+\index*256)
    mov eax,r\L\()d
    and eax,1
    mov edx,eax
    shl rdx,63
    vmovq xmm15,rdx
    .if \index==2
    SITE \L
    shr r\P\()d,2
    shr r\Q\()d,2
    cmp r\P\()d,[r\L+S_LOW+rax*4]
    jne 1f
    xor eax,1
    cmp r\Q\()d,[r\L+S_LOW+rax*4]
    je .Lreject
1:  shl r\P,6
    shl r\Q,6
    add r\P,r12
    add r\Q,r12
    .else
    SITE \P
    SITE \Q
    SITE \L
    .endif
    vmovdqa xmm0,[r\P]
    vmovdqa xmm5,[r\Q]
    vinserti128 ymm3,ymm0,xmm5,1
    vbroadcasti128 ymm1,[r\L]
    vpsubd ymm3,ymm3,ymm1
    vpsubd xmm5,xmm5,xmm0
    vpshufd xmm8,xmm5,0x50
    .if \index!=2
    vextracti128 xmm6,ymm3,1
    vpshufd xmm7,xmm1,0xee
    vpsubd xmm7,xmm7,xmm6
    vpxor xmm9,xmm9,xmm9
    vpsubd xmm6,xmm9,xmm6
    vpshufd xmm6,xmm6,0x01
    vpshufd xmm7,xmm7,0x01
    vpmuldq xmm6,xmm6,xmm8
    vpmuldq xmm7,xmm7,xmm8
    vpunpcklqdq xmm9,xmm6,xmm7
    vpunpckhqdq xmm10,xmm6,xmm7
    vpsubq xmm9,xmm9,xmm10
    vmovd edx,xmm5
    .if \index==1
    inc eax
    test edx,edx
    mov edx,3
    cmovg eax,edx
    .else
    xor eax,3
    dec eax
    test edx,edx
    mov edx,3
    cmovl eax,edx
    .endif
    vmovmskpd edx,xmm9
    test edx,eax
    jz .Lreject
    .endif
    vpshufd ymm2,ymm1,0xaf
    vpshufd ymm4,ymm3,0x50
    vpmuldq ymm4,ymm4,ymm2
    vpshufd ymm9,ymm4,0xee
    vpsubq ymm4,ymm4,ymm9
    vextracti128 xmm9,ymm4,1
    vpunpcklqdq xmm4,xmm4,xmm9
    vpshufd xmm3,xmm1,0xfa
    vpmuldq xmm3,xmm3,xmm8
    vpmuldq xmm2,xmm2,xmm8
    vpmuldq xmm8,xmm8,xmm8
    vpunpcklqdq xmm9,xmm3,xmm2
    vpunpckhqdq xmm10,xmm3,xmm2
    vpaddq xmm3,xmm9,xmm10
    vpsubq xmm2,xmm9,xmm10
    vpblendd xmm3,xmm3,xmm2,12
    vpshufd xmm9,xmm8,0xee
    vpaddq xmm8,xmm8,xmm9
    vcvtqq2pd xmm3,xmm3
    vcvtqq2pd xmm4,xmm4
    vcvtqq2pd xmm8,xmm8
    vmovddup xmm9,[r\L+S_INV]
    vmovddup xmm15,xmm15
    vxorpd xmm9,xmm9,xmm15
    vmulpd xmm4,xmm4,xmm9
    vmulpd xmm3,xmm3,xmm9
    vpxor xmm15,xmm15,xmm15
    vcmppd k1,xmm4,xmm15,1
    ktestb k1,k1
    jnz .Lvague
    vpermilpd xmm6,xmm4,1
    vaddsd xmm7,xmm4,xmm6
    vmulsd xmm6,xmm6,xmm4
    vsqrtsd xmm6,xmm6,xmm6
    vaddsd xmm6,xmm6,xmm6
    vsqrtsd xmm8,xmm8,xmm8
    vpermilpd xmm9,xmm3,1
    vxorpd xmm3,xmm3,[rip+.Lsign]{1to2}
    vmulsd xmm10,xmm3,xmm7
    vmulsd xmm11,xmm6,xmm8
    .if \index!=2
    vxorpd xmm11,xmm11,[rip+.Lsign]{1to2}
    .endif
    vandpd xmm12,xmm3,[rip+.Labs]{1to2}
    vaddsd xmm13,xmm12,xmm6
    vsubsd xmm14,xmm12,xmm6
    vcmpsd k1,xmm10,xmm15,29
    vcmpsd k2,xmm11,xmm15,29
    kxorb k1,k1,k2
    vaddsd xmm1,xmm10,xmm11
    vmulsd xmm2,xmm9,xmm9
    vaddsd xmm2,xmm2,xmm2
    vsubsd xmm2{k1},xmm10,xmm11
    vmulsd xmm14,xmm14,xmm13
    vmulsd xmm1{k1},xmm14,[rip+.Lhalf]
    vucomisd xmm2,xmm15
    je .Lvague
    vmovsd xmm9,[rip+.Lone]
    vdivsd xmm2,xmm9,xmm2
    vmulsd xmm1,xmm1,xmm2
    vmulsd xmm13,xmm13,xmm13
    vmulsd xmm13,xmm13,xmm2
    vmulsd xmm13{k1}{z},xmm13,[rip+.Lhalf]
    vandpd xmm13,xmm13,[rip+.Labs]{1to2}
    vandpd xmm14,xmm1,[rip+.Labs]{1to2}
    vaddsd xmm13,xmm13,xmm14
    vaddsd xmm12,xmm12,xmm8
    vfmadd213sd xmm13,xmm12,xmm7
    vaddsd xmm13,xmm13,xmm8
    vmulsd xmm7,xmm7,[rip+.Lhalf]
    vfmadd231sd xmm7,xmm1,xmm3
    vcvtdq2pd xmm5,xmm5
    vpermilpd xmm6,xmm5,1
    vfmadd231sd xmm7,xmm5,[rip+.Lhalf]
    vfnmadd231sd xmm7,xmm1,xmm6
    vcvtdq2pd xmm2,[r\P]
    vaddsd xmm0,xmm2,xmm7
    vmovapd xmm3,xmm13
    ACCEPT
    cmp dword ptr [r\L+S_DX],0
    jne .Lcommit
    vpermilpd xmm2,xmm2,1
    vfmadd213sd xmm1,xmm5,xmm2
    vfmadd231sd xmm1,xmm6,[rip+.Lhalf]
    jmp .Lupright
.endm

SHAPE_PPS 1, 8, 9, 10, 3
SHAPE_PPS 2, 8, 10, 9, 2
SHAPE_PSS 3, 8, 9, 10, 1
SHAPE_PPS 4, 9, 10, 8, 1
SHAPE_PSS 5, 9, 8, 10, 2
SHAPE_PSS 6, 10, 8, 9, 3

.p2align 6
.Lshape0:
    EVENT_HEAD 8, 9, 10, 0
    SITE 8
    SITE 9
    SITE 10
    vmovq xmm0,[r9]
    vmovq xmm1,[r8]
    vmovq xmm2,[r10]
    vpsubd xmm1,xmm1,xmm0
    vpsubd xmm2,xmm2,xmm0
    vpshufd xmm3,xmm1,0x50
    vpshufd xmm4,xmm2,0x01
    vpshufd xmm5,xmm2,0x50
    vpmuldq xmm6,xmm3,xmm4
    vpshufd xmm7,xmm6,0xee
    vpsubq xmm6,xmm6,xmm7
    vmovq rax,xmm6
    test rax,rax
    jle .Lreject
    vpmuldq xmm3,xmm3,xmm3
    vpmuldq xmm5,xmm5,xmm5
    vpunpcklqdq xmm7,xmm3,xmm5
    vpunpckhqdq xmm8,xmm3,xmm5
    vpaddq xmm7,xmm7,xmm8
    vcvtqq2pd xmm6,xmm6
    vcvtqq2pd xmm7,xmm7
    vcvtdq2pd xmm1,xmm1
    vcvtdq2pd xmm2,xmm2
    vmovsd xmm3,[rip+.Lhalf]
    vdivsd xmm6,xmm3,xmm6
    vmovddup xmm8,xmm7
    vpermilpd xmm9,xmm7,3
    vmovddup xmm6,xmm6
    vpermilpd xmm10,xmm2,1
    vpermilpd xmm11,xmm1,1
    vmulpd xmm12,xmm10,xmm8
    vfnmadd231pd xmm12,xmm11,xmm9
    vmulpd xmm12,xmm12,xmm6
    vmulpd xmm13,xmm12,xmm12
    vpermilpd xmm14,xmm13,1
    vaddsd xmm13,xmm13,xmm14
    vsqrtsd xmm13,xmm13,xmm13
    vaddsd xmm13,xmm13,xmm12
    vcvtdq2pd xmm4,xmm0
    vaddsd xmm0,xmm4,xmm13
    vandpd xmm1,xmm1,[rip+.Labs]{1to2}
    vandpd xmm2,xmm2,[rip+.Labs]{1to2}
    vpermilpd xmm10,xmm2,1
    vpermilpd xmm11,xmm1,1
    vaddsd xmm2,xmm2,xmm10
    vaddsd xmm1,xmm1,xmm11
    vmulsd xmm2,xmm2,xmm8
    vfmadd231sd xmm2,xmm1,xmm9
    vmulsd xmm3,xmm2,xmm6
    ACCEPT
    jmp .Lcommit

.p2align 6
.Lshape7:
    mov eax,r8d
    xor eax,r9d
    cmp eax,4
    jb .Lreject
    mov eax,r10d
    xor eax,r9d
    cmp eax,4
    jb .Lreject
    EVENT_HEAD 8, 9, 10, 3
    mov eax,r8d
    mov edx,r10d
    and eax,1
    and edx,1
    lea eax,[rax+rdx*2]
    mov edx,r9d
    and edx,1
    shl eax,4
    shl edx,4
    SITE 8
    SITE_FLIPS
    SITE 9
    SITE 10
    vmovdqa xmm0,[r8]
    vmovdqa xmm1,[r9]
    vmovdqa xmm2,[r10]
    vinserti128 ymm3,ymm0,xmm2,1
    vpbroadcastq ymm4,xmm1
    vpsubd ymm4,ymm4,ymm3
    vpshufd ymm5,ymm3,0xaf
    vpshufd ymm4,ymm4,0x50
    vpmuldq ymm4,ymm4,ymm5
    vpshufd ymm6,ymm4,0xee
    vpsubq ymm4,ymm4,ymm6
    vextracti128 xmm6,ymm4,1
    vpunpcklqdq xmm4,xmm4,xmm6
    vpshufd xmm5,xmm0,0xfa
    vpshufd xmm6,xmm1,0xaf
    vpshufd xmm7,xmm2,0xaf
    vpshufd xmm8,xmm1,0xfa
    vpmuldq xmm6,xmm5,xmm6
    vpmuldq xmm5,xmm5,xmm7
    vpmuldq xmm7,xmm8,xmm7
    vpunpcklqdq xmm8,xmm6,xmm5
    vpunpckhqdq xmm9,xmm6,xmm5
    vpsubq xmm8,xmm8,xmm9
    vpshufd xmm9,xmm7,0xee
    vpsubq xmm7,xmm7,xmm9
    vcvtqq2pd xmm4,xmm4
    vcvtqq2pd xmm8,xmm8
    vcvtqq2pd xmm7,xmm7
    vmovsd xmm9,[r8+S_INV]
    vmovhpd xmm9,xmm9,[r10+S_INV]
    vxorpd xmm9,xmm9,xmm12
    vmovsd xmm10,[r9+S_INV]
    vxorpd xmm10,xmm10,xmm13
    vmulpd xmm4,xmm4,xmm9
    vpermilpd xmm11,xmm9,1
    vunpcklpd xmm14,xmm10,xmm11
    vmovddup xmm15,xmm9
    vmulpd xmm14,xmm14,xmm15
    vmulpd xmm8,xmm8,xmm14
    vmulsd xmm7,xmm7,xmm10
    vmulsd xmm7,xmm7,xmm11
    vmovsd xmm5,[r8+S_NY]
    vmovhpd xmm5,xmm5,[r10+S_NY]
    vxorpd xmm5,xmm5,xmm12
    vmovsd xmm6,[r9+S_NY]
    vxorpd xmm6,xmm6,xmm13
    vpermilpd xmm9,xmm8,1
    vaddsd xmm10,xmm8,xmm7
    vsubsd xmm10,xmm10,xmm9
    vpermilpd xmm11,xmm5,1
    vsubsd xmm11,xmm11,xmm6
    vaddsd xmm11,xmm11,xmm7
    vsubsd xmm6,xmm6,xmm5
    vaddsd xmm6,xmm6,xmm8
    vpermilpd xmm5,xmm4,1
    vmulsd xmm11,xmm11,xmm4
    vfmadd231sd xmm11,xmm6,xmm5
    vpxor xmm15,xmm15,xmm15
    vucomisd xmm10,xmm15
    je .Lsecond_try
    vmovsd xmm14,[rip+.Lone]
    vdivsd xmm10,xmm14,xmm10
    vmulsd xmm11,xmm11,xmm10
    vcvtdq2pd xmm2,xmm1
    vaddsd xmm0,xmm2,xmm11
    vandpd xmm6,xmm4,[rip+.Labs]{1to2}
    vandpd xmm7,xmm5,[rip+.Labs]{1to2}
    vandpd xmm8,xmm11,[rip+.Labs]{1to2}
    vandpd xmm9,xmm10,[rip+.Labs]{1to2}
    vaddsd xmm3,xmm6,xmm7
    vaddsd xmm3,xmm3,xmm8
    vmulsd xmm3,xmm3,xmm9
    vandpd xmm8,xmm0,[rip+.Labs]{1to2}
    vaddsd xmm8,xmm8,xmm3
    vucomisd xmm8,[rip+.Llimit]
    ja .Lsecond_try
    jp .Lsecond_try
    cmp dword ptr [r8+S_DX],0
    je 1f
    cmp dword ptr [r9+S_DX],0
    je 1f
    cmp dword ptr [r10+S_DX],0
    jne .Lcommit
1:  vmovsd xmm1,[r9+S_NX]
    vxorpd xmm1,xmm1,xmm13
    vmovsd xmm3,[r8+S_NX]
    vxorpd xmm3,xmm3,xmm12
    vpermilpd xmm12,xmm12,1
    vmovsd xmm6,[r10+S_NX]
    vxorpd xmm6,xmm6,xmm12
    vsubsd xmm6,xmm1,xmm6
    vsubsd xmm3,xmm3,xmm1
    vmulsd xmm6,xmm6,xmm4
    vfmadd231sd xmm6,xmm3,xmm5
    vmulsd xmm6,xmm6,xmm10
    vandpd xmm3,xmm6,[rip+.Labs]{1to2}
    vmulsd xmm3,xmm3,xmm9
    vucomisd xmm3,[rip+.Llimit]
    ja .Lvague
    jp .Lvague
    vpermilpd xmm2,xmm2,1
    vaddsd xmm1,xmm6,xmm2
    jmp .Lupright

.p2align 4
.Lsecond_try:
    sub rsp,136
    vmovsd [rsp+120],xmm4
    vmovsd [rsp+128],xmm5
    .irp n,0,1,2
    .if \n==0
    .set at,8
    .elseif \n==1
    .set at,9
    .else
    .set at,10
    .endif
    SECOND_LOAD \n, %at
    .endr
    mov rax,[rsp]
    imul rax,[rsp+24]
    mov rdx,[rsp+8]
    imul rdx,[rsp+16]
    sub rax,rdx
    mov [rsp+48],rax
    mov rax,[rsp+16]
    imul rax,[rsp+40]
    mov rdx,[rsp+24]
    imul rdx,[rsp+32]
    sub rax,rdx
    mov [rsp+56],rax
    mov rax,[rsp+32]
    imul rax,[rsp+8]
    mov rdx,[rsp+40]
    imul rdx,[rsp]
    sub rax,rdx
    mov [rsp+64],rax
    movsxd rax,dword ptr [r9+S_X]
    movsxd rdx,dword ptr [r8+S_X]
    sub rax,rdx
    imul rax,[rsp+8]
    mov [rsp+72],rax
    movsxd rax,dword ptr [r9+S_Y]
    movsxd rdx,dword ptr [r8+S_Y]
    sub rax,rdx
    imul rax,[rsp]
    sub [rsp+72],rax
    movsxd rax,dword ptr [r9+S_X]
    movsxd rdx,dword ptr [r10+S_X]
    sub rax,rdx
    imul rax,[rsp+40]
    mov [rsp+80],rax
    movsxd rax,dword ptr [r9+S_Y]
    movsxd rdx,dword ptr [r10+S_Y]
    sub rax,rdx
    imul rax,[rsp+32]
    sub [rsp+80],rax
    fild qword ptr [rsp+48]
    fmul st,st(1)
    fild qword ptr [rsp+56]
    fmul st,st(4)
    faddp
    fild qword ptr [rsp+64]
    fmul st,st(3)
    faddp
    fild qword ptr [rsp+16]
    fmul st,st(2)
    fild qword ptr [rsp+32]
    fmul st,st(4)
    fsubp
    fild qword ptr [rsp+56]
    faddp
    fild qword ptr [rsp+72]
    fmulp
    fild qword ptr [rsp]
    fmul st,st(4)
    fild qword ptr [rsp+16]
    fmul st,st(6)
    fsubp
    fild qword ptr [rsp+48]
    faddp
    fild qword ptr [rsp+80]
    fmulp
    faddp
    fdiv st,st(1)
    fst qword ptr [rsp+88]
    fild dword ptr [r9+S_X]
    faddp
    fstp qword ptr [rsp+96]
    fild qword ptr [rsp+24]
    fmul st,st(2)
    fild qword ptr [rsp+40]
    fmul st,st(4)
    fsubp
    fild qword ptr [rsp+72]
    fmulp
    fild qword ptr [rsp+8]
    fmul st,st(4)
    fild qword ptr [rsp+24]
    fmul st,st(6)
    fsubp
    fild qword ptr [rsp+80]
    fmulp
    faddp
    fdiv st,st(1)
    fst qword ptr [rsp+104]
    fild dword ptr [r9+S_Y]
    faddp
    fstp qword ptr [rsp+112]
    fdivp
    fmulp
    fmulp
    fstp qword ptr [rsp+72]
    vmovsd xmm0,[rsp+96]
    vmovsd xmm1,[rsp+112]
    vmovsd xmm3,[rsp+88]
    vmovsd xmm4,[rsp+104]
    vmovsd xmm5,[rsp+120]
    vmovsd xmm6,[rsp+128]
    vmovsd xmm7,[rsp+72]
    add rsp,136
    .irp r,3,4,5,6,7
    vandpd xmm\r,xmm\r,[rip+.Labs]{1to2}
    .endr
    vaddsd xmm3,xmm3,xmm4
    vaddsd xmm3,xmm3,xmm5
    vaddsd xmm3,xmm3,xmm6
    vmulsd xmm3,xmm3,xmm7
    vucomisd xmm3,[rip+.Lwider]
    ja .Lvague
    jp .Lvague
    vandpd xmm3,xmm0,[rip+.Labs]{1to2}
    vandpd xmm4,xmm1,[rip+.Labs]{1to2}
    vaddsd xmm3,xmm3,xmm4
    vucomisd xmm3,[rip+.Llimit]
    ja .Lvague
    jp .Lvague
    jmp .Lupright

.p2align 5
.Lmaybe_far:
    vmulsd xmm4,xmm3,[rip+.Lfar_slack]
    vaddsd xmm4,xmm4,[rip+.Lfar]
    vmulsd xmm5,xmm0,[rip+.Lhalf]
    vucomisd xmm5,xmm4
    jbe .Lvague
    .irp o,E_A,E_B,E_C
    mov eax,[r11+\o]
    test al,2
    jz 1f
    SITE_OF 9, eax
    cmp dword ptr [r9+S_DX],0
    je .Lvague
1:
    .endr
    jmp .Lcommit

.p2align 5
.Lvague:
    mov r10d,6
    call .Lsettle_event
    vmovsd xmm0,[r11+E_LOWER]
    vmovsd xmm1,[r11+E_Y]
    vucomisd xmm0,xmm0
    jnp .Lupright
    or dword ptr [rbx+C_TROUBLE],TROUBLE_REFUSED
    jmp .Lreject

.p2align 5
.Lupright:
    xor r10d,r10d
.Lupright_next:
    mov eax,[r11+r10*4]
    test al,2
    jz .Lupright_ok
    SITE_OF 9, eax
    cmp dword ptr [r9+S_DX],0
    jne .Lupright_ok
    test al,1
    jz .Lupright_range
    test byte ptr [r11+E_STATE],4
    jnz .Lupright_range
    or byte ptr [r11+E_STATE],4
    mov edx,[r9+S_X]
    mov [r11+E_WALL],edx
    vpxor xmm0,xmm0,xmm0
    vcvtsi2sd xmm0,xmm0,edx
.Lupright_range:
    mov eax,[r9+S_Y]
    mov edx,[r9+S_DY]
    add edx,eax
    vpxor xmm2,xmm2,xmm2
    vpxor xmm3,xmm3,xmm3
    vcvtsi2sd xmm2,xmm2,eax
    vcvtsi2sd xmm3,xmm3,edx
    test byte ptr [r11+E_STATE],2
    jnz .Lupright_exact
    vmovsd xmm4,[rip+.Lupright_near]
    vsubsd xmm5,xmm2,xmm4
    vucomisd xmm5,xmm1
    ja .Lreject
    vaddsd xmm6,xmm3,xmm4
    vucomisd xmm1,xmm6
    ja .Lreject
    vaddsd xmm5,xmm2,xmm4
    vsubsd xmm6,xmm3,xmm4
    vucomisd xmm1,xmm5
    jbe .Lupright_end
    vucomisd xmm6,xmm1
    ja .Lupright_ok
.Lupright_end:
    .irp o,E_A,E_B,E_C
    mov r8d,[r11+\o]
    test r8b,2
    jnz 1f
    and r8d,-4
    shl r8,4
    add r8,r12
    mov eax,[r8+S_X]
    cmp eax,[r9+S_X]
    jne 1f
    mov eax,[r8+S_Y]
    sub eax,[r9+S_Y]
    je 2f
    cmp eax,[r9+S_DY]
    jne 1f
2:  vpxor xmm5,xmm5,xmm5
    vcvtsi2sd xmm5,xmm5,dword ptr [r8+S_Y]
    vsubsd xmm5,xmm5,xmm1
    vandpd xmm5,xmm5,[rip+.Labs]{1to2}
    vucomisd xmm5,xmm4
    jbe .Lupright_ok
1:
    .endr
    mov [rbx+C_T0],r10d
    vmovsd [rbx+C_ONE+8],xmm0
    mov r10d,2
    call .Lsettle_event
    mov r10d,[rbx+C_T0]
    vmovsd xmm0,[rbx+C_ONE+8]
    vmovsd xmm1,[r11+E_Y]
    jmp .Lupright_next
.Lupright_exact:
    vmovq rax,xmm1
    vmovq rdx,xmm2
    call .Lcompare64
    cmp eax,-1
    je .Lreject
    vmovq rax,xmm1
    vmovq rdx,xmm3
    call .Lcompare64
    cmp eax,1
    je .Lreject
.Lupright_ok:
    inc r10d
    cmp r10d,3
    jb .Lupright_next
    jmp .Lcommit

.p2align 5
.Lcompare64:
    mov r8,1
    shl r8,63
    test rax,rax
    js 1f
    neg rax
    add rax,r8
1:  test rdx,rdx
    js 1f
    neg rdx
    add rdx,r8
1:  cmp rax,rdx
    ja 1f
    sub rdx,rax
    xor eax,eax
    cmp rdx,64
    seta al
    ret
1:  sub rax,rdx
    xor edx,edx
    cmp rax,64
    seta dl
    mov eax,edx
    neg eax
    ret

.p2align 5
.Lsettle_event:
    mov [rbx+C_ONE],r11
    lea r8,[rbx+C_ONE]
    mov r9d,1

.set B_ROWS,0
.set B_QUICK,16*64
.set B_LANES,19*64
.set B_FRAME,21*64
.p2align 5
.Lsettle:
    push rbp
    mov rbp,rsp
    push rcx
    push r11
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    and rsp,-64
    sub rsp,B_FRAME
    mov r13,r8
    mov r14d,r9d
    mov r15d,r10d
    xor ecx,ecx
.Lsettle_shape:
    xor r8d,r8d
    xor esi,esi
.Lsettle_scan:
    cmp esi,r14d
    jae .Lsettle_rest
    mov r11,[r13+rsi*8]
    inc esi
    cmp cl,[r11+E_SHAPE]
    jne .Lsettle_scan
    mov eax,r15d
    shr eax,2
    mov edx,r15d
    and edx,2
    or eax,edx
    mov dl,[r11+E_STATE]
    and dl,al
    cmp dl,al
    je .Lsettle_scan
    mov [rsp+B_LANES+r8*8],r11
    lea rdi,[rsp+r8*8]
    call .Lfill_lane
    inc r8d
    cmp r8d,8
    jb .Lsettle_scan
    call .Lsettle_batch
    xor r8d,r8d
    jmp .Lsettle_scan
.Lsettle_rest:
    test r8d,r8d
    jz 1f
    call .Lsettle_batch
1:  inc ecx
    cmp ecx,4
    jb .Lsettle_shape
    lea rsp,[rbp-64]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop r11
    pop rcx
    pop rbp
    ret

.p2align 5
.Lfill_lane:
    xor r9d,r9d
    .irp o,E_A,E_B,E_C
    mov eax,[r11+\o]
    mov edx,eax
    and edx,-4
    shl rdx,4
    mov r10,[rbx+C_SITES]
    add rdx,r10
    vmovdqa xmm0,[rdx]
    vpshufd xmm1,xmm0,0xee
    vpaddd xmm1,xmm1,xmm0
    test al,2
    jz 1f
    test al,1
    jz 2f
    vpunpcklqdq xmm0,xmm1,xmm0
    jmp 3f
2:  vpunpcklqdq xmm0,xmm0,xmm1
3:  vpmovsxdq ymm0,xmm0
    vmovq [rdi+r9],xmm0
    vpextrq [rdi+r9+64],xmm0,1
    vextracti128 xmm0,ymm0,1
    vmovq [rdi+r9+128],xmm0
    vpextrq [rdi+r9+192],xmm0,1
    add r9d,256
    jmp 4f
1:  vpmovsxdq xmm0,xmm0
    vmovq [rdi+r9],xmm0
    vpextrq [rdi+r9+64],xmm0,1
    add r9d,128
4:
    .endr
    xor eax,eax
    cmp byte ptr [r11+E_INDEX],2
    sete al
    neg rax
    mov [rdi+ROW_FLIP],rax
    ret

.p2align 5
.Lsettle_batch:
    push rcx
    push rsi
    push r8
    push r8
    .set V,40
    mov eax,-1
    shlx eax,eax,r8d
    kmovb k1,eax
    kortestb k1,k1
    jz 2f
    mov edx,13
    lea rdi,[rsp+V]
1:  vpbroadcastq zmm0,[rdi]
    vmovdqa64 zmm1,[rdi]
    vmovdqa64 zmm1{k1},zmm0
    vmovdqa64 [rdi],zmm1
    add rdi,64
    dec edx
    jnz 1b
2:  lea rdi,[rsp+V]
    call .Lquick_shape
    mov r12d,eax
    cmp dword ptr [rsp+24],0
    jne 1f
    mov edx,eax
    shr edx,16
    or r12d,edx
1:  mov eax,-1
    mov ecx,[rsp]
    bzhi eax,eax,ecx
    imul eax,eax,0x10101
    and r12d,eax
    xor esi,esi
    test r12d,0xff
    setnz sil
    test r12d,0xff00
    setnz al
    movzx eax,al
    lea esi,[rsi+rax*2]
    test r12d,0xff0000
    setnz al
    movzx eax,al
    lea esi,[rsi+rax*4]
    mov eax,r15d
    or eax,1
    and esi,eax
    test esi,r15d
    jz .Lsettle_store
    .irp n,0,1,2
    vmovapd zmm0,[rsp+V+(13+\n)*64]
    vmovapd [rsp+V+B_QUICK+\n*64],zmm0
    .endr
    lea rdi,[rsp+V]
    mov rcx,[rsp+24]
    call .Lexact_shape
    xor edx,edx
    mov ecx,r12d
    shr ecx,8
    test r15d,2
    cmovnz edx,ecx
    shr ecx,8
    or ecx,edx
    test r15d,4
    cmovnz edx,ecx
    and edx,eax
    test edx,0xff
    jz 1f
    or dword ptr [rbx+C_TROUBLE],TROUBLE_REFUSED
1:  mov eax,r12d
    .irp n,0,1,2
    kmovb k1,eax
    vmovapd zmm0,[rsp+V+B_QUICK+\n*64]
    vmovapd zmm0{k1},[rsp+V+(13+\n)*64]
    vmovapd [rsp+V+(13+\n)*64],zmm0
    shr eax,8
    .endr
.Lsettle_store:
    mov ecx,[rsp]
    lea rsi,[rsp+V+B_LANES]
    lea rdi,[rsp+V+13*64]
1:  mov r11,[rsi]
    test r15d,2
    jz 2f
    mov rax,[rdi+64]
    mov [r11+E_Y],rax
    or byte ptr [r11+E_STATE],2
2:  test r15d,4
    jz 2f
    mov rax,[rdi+128]
    mov [r11+E_LOWER],rax
    or byte ptr [r11+E_STATE],1
2:  add rsi,8
    add rdi,8
    dec ecx
    jnz 1b
    pop r8
    pop r8
    pop rsi
    pop rcx
    ret

.p2align 4
.Lquick_shape:
    cmp ecx,2
    jb 1f
    je .Lquick_corner
    jmp av_quick_sss
1:  test ecx,ecx
    jz av_quick_ppp
    jmp av_quick_pps
.Lquick_corner:
    call av_quick_pss
    vmovdqa64 zmm0,[rdi]
    vmovdqa64 zmm1,[rdi+64]
    vmovdqa64 zmm2,[rdi+2*64]
    vmovdqa64 zmm3,[rdi+3*64]
    vpsubq zmm4,zmm2,[rdi+4*64]
    vpsubq zmm5,zmm3,[rdi+5*64]
    vpsubq zmm2,zmm0,zmm2
    vpsubq zmm3,zmm1,zmm3
    vpmuldq zmm6,zmm4,zmm3
    vpmuldq zmm7,zmm5,zmm2
    vpcmpeqq k1,zmm6,zmm7
    vmovdqa64 zmm2,[rdi+6*64]
    vmovdqa64 zmm3,[rdi+7*64]
    vpsubq zmm6,zmm2,[rdi+8*64]
    vpsubq zmm7,zmm3,[rdi+9*64]
    vpsubq zmm2,zmm0,zmm2
    vpsubq zmm3,zmm1,zmm3
    vpmuldq zmm0,zmm6,zmm3
    vpmuldq zmm1,zmm7,zmm2
    vpcmpeqq k1{k1},zmm0,zmm1
    vpmuldq zmm0,zmm4,zmm7
    vpmuldq zmm1,zmm5,zmm6
    vpcmpneqq k1{k1},zmm0,zmm1
    kmovb edx,k1
    mov ecx,eax
    shr ecx,8
    or ecx,eax
    mov r9d,eax
    shr r9d,16
    or ecx,r9d
    and ecx,edx
    imul ecx,ecx,0x10101
    or eax,ecx
    mov ecx,2
    ret
.p2align 4
.Lexact_shape:
    cmp ecx,2
    jb 1f
    je av_exact_pss
    jmp av_exact_sss
1:  test ecx,ecx
    jz av_exact_ppp
    jmp av_exact_pps

.p2align 5
.Lpush:
    mov edx,[rbx+C_EVENT_FREE]
    mov r8d,ecx
    shl r8,5
    mov [r13+r8+N_EVENT],edx
    or rax,rdx
    mov r8d,[rbx+C_EVENT_COUNT]
    cmp edx,r8d
    jne 1f
    inc r8d
    mov [rbx+C_EVENT_COUNT],r8d
    mov [rbx+C_EVENT_FREE],r8d
    jmp 2f
1:  mov r8d,[r11+E_X]
    mov [rbx+C_EVENT_FREE],r8d
2:  mov r8d,[rbx+C_HEAP_SIZE]
    inc dword ptr [rbx+C_HEAP_SIZE]
    push rcx
    call .Lheap_rise
    pop rcx
    ret

.p2align 5
.Lheap_rise:
    mov r9,[rbx+C_HEAP]
1:  test r8d,r8d
    jz 2f
    lea r10d,[r8-1]
    shr r10d,1
    mov rdx,[r9+r10*8]
    call .Llater
    jnc 2f
    mov [r9+r8*8],rdx
    mov r8d,r10d
    jmp 1b
2:  mov [r9+r8*8],rax
    ret

.p2align 5
.Llater:
    mov rcx,rdx
    sub rcx,rax
    mov r11d,TIE_SPAN
    cmp rcx,r11
    jg .Llater_yes
    neg r11
    cmp rcx,r11
    jl .Llater_no
    push rax
    push rdx
    push r8
    push r9
    push r10
    sub rsp,24
    and eax,0xffffff
    and edx,0xffffff
    shl rax,6
    shl rdx,6
    add rax,r14
    add rdx,r14
    mov [rsp],rax
    mov [rsp+8],rdx
    mov r8,rsp
    mov r9d,2
    mov r10d,4
    call .Lsettle
    mov rax,[rsp]
    mov rdx,[rsp+8]
    vmovsd xmm0,[rax+E_LOWER]
    vmovsd xmm1,[rdx+E_LOWER]
    vucomisd xmm1,xmm0
    jne 1f
    mov r8,rsp
    mov r9d,2
    mov r10d,2
    call .Lsettle
    mov rax,[rsp]
    mov rdx,[rsp+8]
    vmovsd xmm0,[rax+E_Y]
    vmovsd xmm1,[rdx+E_Y]
    vucomisd xmm0,xmm1
    jne 1f
    mov dword ptr [rbx+C_TIED],1
1:  add rsp,24
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rax
    vucomisd xmm0,xmm1
    ret
.Llater_yes:
    stc
    ret
.Llater_no:
    clc
    ret

.p2align 5
.Lheap_drop:
    mov r9,[rbx+C_HEAP]
    mov edx,[r9]
    and edx,0xffffff
    mov eax,[rbx+C_EVENT_FREE]
    mov r8d,edx
    shl r8,6
    mov [r14+r8+E_X],eax
    mov [rbx+C_EVENT_FREE],edx
    mov esi,[rbx+C_HEAP_SIZE]
    dec esi
    mov [rbx+C_HEAP_SIZE],esi
    jz 9f
    xor r8d,r8d
1:  lea r10d,[r8*2+2]
    cmp r10d,esi
    jge 3f
    mov rdx,[r9+r10*8]
    mov rax,[r9+r10*8-8]
    mov rcx,rdx
    sub rcx,rax
    add rcx,TIE_SPAN
    cmp rcx,2*TIE_SPAN
    jbe 5f
    cmp rdx,rax
    cmovg rdx,rax
    setg al
    movzx eax,al
    sub r10d,eax
2:  mov [r9+r8*8],rdx
    mov r8d,r10d
    jmp 1b
5:  call .Llater
    jnc 2b
    dec r10d
    mov rdx,rax
    jmp 2b
3:  jne 4f
    dec r10d
    mov rdx,[r9+r10*8]
    mov [r9+r8*8],rdx
    mov r8d,r10d
4:  mov rax,[r9+rsi*8]
    call .Lheap_rise
9:  ret

.macro NEW_NODE
    LOCAL grow, done
    mov eax,[rbx+C_FREE]
    test eax,eax
    jz grow
    mov edx,eax
    shl rdx,5
    mov edx,[r13+rdx+N_NEXT]
    mov [rbx+C_FREE],edx
done:
    .pushsection .text.grow,"ax",@progbits
grow:
    call .Lgrow_nodes
    jmp done
    .popsection
.endm

.p2align 4
.Lgrow_nodes:
    push r9
    push r10
    mov eax,[rbx+C_SLOTS]
    lea edx,[rax+1]
    mov [rbx+C_SLOTS],edx
    test eax,7
    jnz 1f
    vpbroadcastq zmm1,[rip+.Lempty]
    vmovdqa64 [r15+rax*8],zmm1
    test eax,63
    jnz 2f
    vmovdqa64 [rbp+rax],zmm1
    inc dword ptr [rbx+C_GROUP_VECTORS]
    mov edx,[rbx+C_GROUP_VECTORS]
    cmp edx,BIG+1
    jb 2f
    mov r8,[rbx+C_SUPER]
    jne 3f
    vmovdqa64 [r8+128],zmm1
    vmovdqa64 zmm3,zmm1
    mov r9d,BIG
4:  mov r10d,r9d
    shl r10,6
    vmovdqa64 zmm1,[rbp+r10-64]
    SMALLEST 1, 2
    vmovq [r8+r9*8-8],xmm1
    dec r9d
    jnz 4b
    vmovdqa64 zmm1,zmm3
3:  dec edx
    test edx,7
    jnz 2f
    vmovdqa64 [r8+rdx*8],zmm1
2:  test eax,15
    jnz 1f
    vpbroadcastd zmm1,[rip+.Lyfree]
    mov r8,[rbx+C_NODEY]
    vmovdqa64 [r8+rax*4],zmm1
1:  pop r10
    pop r9
    ret

.macro ERASE_NODE
    mov r8d,ecx
    shl r8,5
    mov eax,[r13+r8+N_PREV]
    mov edx,[r13+r8+N_NEXT]
    mov r9d,eax
    shl r9,5
    mov [r13+r9+N_NEXT],edx
    shl rdx,5
    mov [r13+rdx+N_PREV],eax
    mov dword ptr [r13+r8+N_LEFT],-1
    mov eax,[rbx+C_FREE]
    mov [r13+r8+N_NEXT],eax
    mov [rbx+C_FREE],ecx
    mov rax,[rbx+C_NODEY]
    mov dword ptr [rax+rcx*4],0x60000000
.endm

.macro NEW_EDGE a, b
    vpternlogd ymm0,ymm0,ymm0,0xff
    vmovdqa [rdi],ymm0
    mov eax,r\a\()d
    xor eax,r\b\()d
    mov edx,3
    test eax,2
    jz 7f
    mov eax,r\a\()d
    mov edx,r\b\()d
    test eax,2
    cmovz eax,r\b\()d
    cmovz edx,r\a\()d
    and eax,-4
    shl rax,4
    shr edx,2
    xor r8d,r8d
    cmp edx,[r12+rax+S_LOW]
    sete r8b
    cmp edx,[r12+rax+S_HIGH]
    sete dl
    or r8b,dl
    mov edx,2
    sub edx,r8d
7:  mov eax,r\a\()d
    and eax,-4
    or eax,edx
    mov [rdi],eax
    mov eax,r\b\()d
    and eax,-4
    or eax,edx
    mov [rdi+16],eax
    mov rax,rdi
    sub rax,[rbx+C_HALF]
    shr rax,4
    add rdi,32
.endm

.macro POINT_ARC reg, x
    vmovq xmm3,[r\reg]
    vpsubd xmm3,xmm3,xmm0
    vcvtdq2pd xmm3,xmm3
    vmulpd xmm4,xmm3,xmm3
    vpermilpd xmm5,xmm4,1
    vaddsd xmm4,xmm4,xmm5
    vaddsd xmm3,xmm3,xmm3
    vdivsd xmm\x,xmm4,xmm3
.endm
.macro SEGMENT_ARC reg, x
    LOCAL upright, done
    mov eax,r\reg\()d
    and eax,1
    SITE \reg
    vmovdqa xmm3,[r\reg]
    vpsubd xmm4,xmm0,xmm3
    cmp dword ptr [r\reg+S_DX],0
    je upright
    vpshufd xmm3,xmm3,0xfa
    vpshufd xmm4,xmm4,0x01
    vpmuldq xmm3,xmm3,xmm4
    vpshufd xmm4,xmm3,0xee
    vpsubq xmm3,xmm3,xmm4
    vcvtqq2pd xmm3,xmm3
    vmulsd xmm\x,xmm3,[r\reg+rax*8+S_K0]
    jmp done
upright:
    vpxor xmm3,xmm3,xmm3
    vpsubd xmm3,xmm3,xmm4
    vcvtdq2pd xmm3,xmm3
    vmulsd xmm\x,xmm3,[rip+.Lhalf]
done:
.endm

.p2align 6
.Lbefore:
    shl rax,5
    mov r8d,[r13+rax+N_LEFT]
    mov r9d,[r13+rax+N_RIGHT]
    mov eax,r8d
    or eax,3
    cmp eax,r9d
    mov eax,r8d
    cmovb eax,r9d
    mov edx,eax
    and edx,-4
    shl rdx,4
    mov edx,[r12+rdx+S_X]
    cmp edx,[r11+S_X]
    jl .Lreaches
    mov edx,r8d
    xor edx,r9d
    cmp edx,4
    jb .Lheight_pair
    cmp eax,r8d
    jne .Lheight_right
    SITE_OF 9, r8d
    mov eax,[r9+S_Y]
    test r8b,2
    jz 1f
    cmp dword ptr [r9+S_DX],0
    mov edx,r8d
    je 2f
    xor edx,1
2:  test edx,1
    jz 1f
    add eax,[r9+S_DY]
1:  xor edx,edx
    xor r9d,r9d
    sub eax,[r11+S_Y]
    setl dl
    add eax,64
    cmp eax,128
    seta r9b
    ret
.Lheight_pair:
    SITE_OF 9, r8d
    mov eax,[r9+S_Y]
    test r8b,1
    jz 1f
    add eax,[r9+S_DY]
1:  xor edx,edx
    xor r9d,r9d
    sub eax,[r11+S_Y]
    setl dl
    add eax,64
    cmp eax,128
    seta r9b
    ret
.Lheight_right:
    mov edx,r9d
    SITE_OF 8, r9d
    mov eax,[r8+S_Y]
    test dl,1
    jz 1f
    add eax,[r8+S_DY]
1:  cmp eax,[r11+S_Y]
    jne 1f
    shr edx,1
    not edx
    and edx,1
    xor r9d,r9d
    ret
1:  mov edx,0
    setl dl
    sub eax,[r11+S_Y]
    add eax,64
    xor r9d,r9d
    cmp eax,128
    seta r9b
    ret

.p2align 5
.Lreaches:
    vmovq xmm0,[r11]
    mov eax,r8d
    and eax,2
    mov edx,r9d
    and edx,2
    lea eax,[rax*2]
    or eax,edx
    jz .Lreach_points
    cmp eax,6
    jne .Lreach_mixed
    mov eax,r8d
    xor eax,r9d
    cmp eax,4
    jb .Lreach_same
    SEGMENT_ARC 8, 1
    SEGMENT_ARC 9, 2
.Lnearer:
    xor edx,edx
    vucomisd xmm2,xmm1
    seta dl
    vsubsd xmm3,xmm1,xmm2
    vandpd xmm3,xmm3,[rip+.Labs]{1to2}
    vandpd xmm1,xmm1,[rip+.Labs]{1to2}
    vandpd xmm2,xmm2,[rip+.Labs]{1to2}
    vminsd xmm4,xmm1,xmm2
    vaddsd xmm1,xmm1,xmm2
    vmulsd xmm1,xmm1,[rip+.Lsure]
    vpxor xmm5,xmm5,xmm5
    vcmpsd k1,xmm3,xmm1,30
    vcmpsd k1{k1},xmm4,xmm5,30
    kmovb r9d,k1
    ret
.Lreach_same:
    mov eax,r8d
    SITE 8
    call .Lacross
    test eax,1
    jz 1f
    neg rdx
1:  xor r9d,r9d
    test rdx,rdx
    setne r9b
    mov edx,0
    setg dl
    ret
.Lreach_points:
    SITE 8
    SITE 9
    mov eax,[r8+S_X]
    mov edx,[r11+S_Y]
    cmp eax,[r9+S_X]
    je 2f
    jl 1f
    cmp edx,[r8+S_Y]
    jg 3f
    xor edx,edx
    jmp 4f
1:  cmp edx,[r9+S_Y]
    jl 3f
    mov edx,1
4:  push rdx
    POINT_ARC 8, 1
    POINT_ARC 9, 2
    call .Lnearer
    pop rdx
    ret
2:  mov eax,[r8+S_Y]
    add eax,[r9+S_Y]
    add edx,edx
    cmp eax,edx
    mov edx,0
    setl dl
    mov r9d,1
    ret
3:  POINT_ARC 8, 1
    POINT_ARC 9, 2
    jmp .Lnearer

.p2align 4
.Lacross:
    push r10
    movsxd rdx,dword ptr [r11+S_Y]
    movsxd r10,dword ptr [r8+S_Y]
    sub rdx,r10
    movsxd r9,dword ptr [r11+S_X]
    movsxd r10,dword ptr [r8+S_X]
    sub r9,r10
    movsxd r10,dword ptr [r8+S_DX]
    imul rdx,r10
    movsxd r10,dword ptr [r8+S_DY]
    imul r9,r10
    sub rdx,r9
    pop r10
    ret

.p2align 5
.Lreach_mixed:
    push rcx
    push rax
    cmp eax,4
    jne 1f
    xchg r8d,r9d
1:
    mov ecx,r9d
    SITE 8
    SITE 9
    vmovdqa xmm3,[r9]
    vpsubd xmm4,xmm0,xmm3
    vpshufd xmm5,xmm3,0xfa
    vpshufd xmm6,xmm4,0x01
    vpmuldq xmm5,xmm5,xmm6
    vpshufd xmm6,xmm5,0xee
    vpsubq xmm5,xmm5,xmm6
    vmovq rdx,xmm5
    mov eax,ecx
    and eax,1
    neg rax
    xor rdx,rax
    sub rdx,rax
    jns .Lmixed_front
    vmovq xmm7,[r8]
    vpsubd xmm7,xmm0,xmm7
    cmp dword ptr [r9+S_DX],0
    je .Lmixed_upright
    vpshufd xmm5,xmm3,0xfa
    vpshufd xmm6,xmm7,0x01
    vpmuldq xmm5,xmm5,xmm6
    vpshufd xmm6,xmm5,0xee
    vpsubq xmm5,xmm5,xmm6
    vmovq rdx,xmm5
    xor rdx,rax
    sub rdx,rax
    jle .Lmixed_curve
    mov edx,ecx
    and edx,1
    cmp dword ptr [rsp],4
    je 1f
    test edx,edx
    jz .Lmixed_arcs
    xor edx,edx
    jmp .Lmixed_known
1:  test edx,edx
    jnz .Lmixed_arcs
    mov edx,1
    jmp .Lmixed_known
.Lmixed_front:
    mov edx,ecx
    not edx
    and edx,1
    jmp .Lmixed_known
.Lmixed_upright:
    vpextrd edx,xmm7,1
    cmp dword ptr [rsp],4
    je 1f
    test edx,edx
    jns .Lmixed_arcs
    xor edx,edx
    jmp .Lmixed_known
1:  test edx,edx
    jle .Lmixed_arcs
    mov edx,1
    jmp .Lmixed_known
.Lmixed_curve:
    vcvtdq2pd xmm7,xmm7
    vpermilpd xmm8,xmm7,1
    vpshufd xmm5,xmm3,0xee
    vcvtdq2pd xmm5,xmm5
    vmovq xmm6,rax
    vpsllq xmm6,xmm6,63
    vmovddup xmm6,xmm6
    vxorpd xmm5,xmm5,xmm6
    vaddsd xmm1,xmm8,xmm7
    vsubsd xmm2,xmm8,xmm7
    vmulsd xmm1,xmm1,xmm5
    vmulsd xmm1,xmm1,xmm2
    vpermilpd xmm6,xmm5,1
    vaddsd xmm6,xmm6,xmm6
    vmulsd xmm6,xmm6,xmm7
    vmulsd xmm6,xmm6,xmm8
    vmovq rax,xmm1
    vmovq rdx,xmm6
    push r8
    call .Lcompare4
    pop r8
    test eax,eax
    jz .Lmixed_arcs
    xor edx,edx
    cmp dword ptr [rsp],4
    sete dl
    cmp eax,1
    sete al
    movzx eax,al
    cmp eax,edx
    je .Lmixed_arcs
.Lmixed_known:
    mov [rsp],edx
    POINT_ARC 8, 1
    mov r9d,ecx
    SEGMENT_ARC 9, 2
    call .Lnearer
    pop rdx
    pop rcx
    ret
.Lmixed_arcs:
    POINT_ARC 8, 1
    mov r9d,ecx
    SEGMENT_ARC 9, 2
    pop rax
    pop rcx
    cmp eax,4
    jne .Lnearer
    call .Lnearer
    xor edx,1
    ret

.p2align 4
.Lcompare4:
    mov r8,1
    shl r8,63
    test rax,rax
    js 1f
    neg rax
    add rax,r8
1:  test rdx,rdx
    js 1f
    neg rdx
    add rdx,r8
1:  cmp rax,rdx
    ja 1f
    sub rdx,rax
    xor eax,eax
    cmp rdx,4
    seta al
    ret
1:  sub rax,rdx
    xor edx,edx
    cmp rax,4
    seta dl
    mov eax,edx
    neg eax
    ret

.p2align 6
.Llocate:
    push rsi
    push rdi
    push rcx
    mov ecx,eax
    xor edi,edi
    test eax,eax
    jz .Lwalk_down
    call .Lbefore
    mov edi,r9d
    test edx,edx
    jz .Lwalk_down
.Lwalk_up:
    mov eax,ecx
    shl rax,5
    mov ecx,[r13+rax+N_NEXT]
    mov eax,ecx
    mov esi,1
    test ecx,ecx
    jz .Lwalk_done
    call .Lbefore
    mov esi,r9d
    test edx,edx
    jz .Lwalk_done
    mov edi,r9d
    jmp .Lwalk_up
.Lwalk_down:
    mov esi,edi
    test ecx,ecx
    jnz 1f
    mov esi,1
1:  mov eax,ecx
    shl rax,5
    mov eax,[r13+rax+N_PREV]
    mov edi,1
    test eax,eax
    jz .Lwalk_done
    mov [rbx+C_T0],eax
    call .Lbefore
    mov edi,r9d
    test edx,edx
    jnz .Lwalk_done
    mov ecx,[rbx+C_T0]
    mov esi,edi
    jmp 1b
.Lwalk_done:
    test edi,esi
    jz .Lwalk_check
.Lwalk_out:
    mov eax,ecx
    pop rcx
    pop rdi
    pop rsi
    ret
.Lwalk_check:
    test esi,esi
    jnz 2f
    mov esi,ecx
1:  mov eax,esi
    shl rax,5
    mov esi,[r13+rax+N_NEXT]
    mov eax,esi
    test eax,eax
    jz 2f
    call .Lbefore
    test edx,edx
    jnz .Lwalk_crooked
    test r9d,r9d
    jz 1b
2:  test edi,edi
    jnz .Lwalk_out
    mov eax,ecx
    shl rax,5
    mov esi,[r13+rax+N_PREV]
1:  mov eax,esi
    shl rax,5
    mov esi,[r13+rax+N_PREV]
    mov eax,esi
    test eax,eax
    jz .Lwalk_out
    call .Lbefore
    test edx,edx
    jz .Lwalk_crooked
    test r9d,r9d
    jz 1b
    jmp .Lwalk_out
.Lwalk_crooked:
    or dword ptr [rbx+C_TROUBLE],TROUBLE_CROOKED
    jmp .Lwalk_out

.p2align 5
.Lclosest:
    vpbroadcastd zmm0,[r11+S_Y]
    mov r8,[rbx+C_NODEY]
    mov edx,[rbx+C_SLOTS]
    add edx,15
    shr edx,4
    shl edx,6
    vpternlogd zmm3,zmm3,zmm3,0xff
    add r8,rdx
    neg rdx
1:  vpsubd zmm1,zmm0,[r8+rdx]
    vpabsd zmm1,zmm1
    vpcmpud k1,zmm1,zmm3,1
    kortestw k1,k1
    jz 2f
    vextracti64x4 ymm2,zmm1,1
    vpminud ymm2,ymm2,ymm1
    vextracti128 xmm4,ymm2,1
    vpminud xmm2,xmm2,xmm4
    vpshufd xmm4,xmm2,0xee
    vpminud xmm2,xmm2,xmm4
    vpshufd xmm4,xmm2,0x55
    vpminud xmm2,xmm2,xmm4
    vpbroadcastd zmm3,xmm2
    vpcmpeqd k1,zmm1,zmm3
    kmovw eax,k1
    tzcnt eax,eax
    lea r9,[r8+rdx]
    sub r9,[rbx+C_NODEY]
    shr r9d,2
    add eax,r9d
2:  add rdx,64
    jnz 1b
    ret

.macro LINK_NODE
    shl rax,5
    add rax,r13
    mov [rax+N_LEFT],r8d
    mov [rax+N_RIGHT],r9d
    mov [rax+N_EDGE],edx
    mov dword ptr [rax+N_EVENT],-1
    mov [rax+N_NEXT],ecx
    shl rcx,5
    mov r8d,[r13+rcx+N_PREV]
    mov [rax+N_PREV],r8d
    sub rax,r13
    shr eax,5
    mov [r13+rcx+N_PREV],eax
    shl r8,5
    mov [r13+r8+N_NEXT],eax
    mov r9,[rbx+C_NODEY]
    mov r8d,[r11+S_Y]
    mov [r9+rax*4],r8d
    mov ecx,eax
.endm

.p2align 6
.Linsert_arc:
    push rsi
    mov [rbx+C_T1],r8d
    mov [rbx+C_T2],r9d
    NEW_EDGE 9, 10
    mov esi,eax
    NEW_NODE
    mov r8d,r10d
    shr r8d,1
    and r8d,1
    xor r8d,r10d
    mov r9d,[rbx+C_T2]
    lea edx,[rsi+1]
    LINK_NODE
    test r10d,2
    jnz 1f
    mov [r11+S_LOW],ecx
    jmp 2f
1:  NEW_NODE
    mov r8d,r10d
    mov r9d,r10d
    xor r9d,1
    mov edx,-1
    LINK_NODE
    mov eax,[r11+S_HIGH]
    shl rax,6
    mov edx,[r12+rax+S_HIGH]
    mov [r12+rax+S_HIGH],ecx
    mov eax,ecx
    shl rax,5
    mov [r13+rax+N_CHAIN],edx
2:  NEW_NODE
    mov r8d,[rbx+C_T1]
    mov r9d,r10d
    mov edx,esi
    LINK_NODE
    pop rsi
    ret

.macro ARC_POINTERS small, wide
    mov eax,\small
    and eax,1
    and \small,-4
    shl \wide,4
    lea eax,[\wide+rax*8]
.endm
.macro REF_OF reg, n
    xor eax,eax
    cmp qword ptr [r12+\n*64+S_DX],0
    setne al
    lea r\reg\()d,[rax*2+\n*4]
.endm

.globl av_sweep
.hidden av_sweep
.type av_sweep,@function
.p2align 6
av_sweep:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp,8
    mov rbx,rdi
    mov r12,[rbx+C_SITES]
    mov r13,[rbx+C_NODES]
    mov r14,[rbx+C_EVENTS]
    mov r15,[rbx+C_KEYS]
    mov rbp,[rbx+C_GROUPS]
    mov rdi,[rbx+C_HALF]
    mov rsi,[rbx+C_VERTEX]
    xor eax,eax
    mov [rbx+C_FREE],eax
    mov [rbx+C_SLOTS],eax
    mov [rbx+C_TROUBLE],eax
    mov [rbx+C_GROUP_VECTORS],eax
    mov [rbx+C_HEAP_SIZE],eax
    mov [rbx+C_EVENT_FREE],eax
    mov [rbx+C_EVENT_COUNT],eax
    mov [rbx+C_NEXT],eax
    .irp n,0,8,16,24
    mov rax,[rbx+C_LISTS+\n]
    mov [rbx+C_ENDS+\n],rax
    .endr
    call .Lgrow_nodes
    vpxor xmm0,xmm0,xmm0
    vmovdqa [r13],ymm0
    mov dword ptr [r13+N_LEFT],-1
    mov dword ptr [r13+N_EVENT],-1
    mov eax,[rbx+C_SITE_COUNT]
    cmp eax,2
    jb .Lsweep_done
    mov ecx,[r12+S_X]
    xor edx,edx
    mov r11,r12
1:  cmp ecx,[r11+S_X]
    jne 2f
    cmp dword ptr [r11+S_DX],0
    jne 2f
    inc edx
    add r11,64
    cmp edx,eax
    jb 1b
2:  cmp edx,1
    ja .Lstart_line
    mov dword ptr [rbx+C_NEXT],2
    lea r11,[r12+64]
    REF_OF 8, 0
    mov r9d,r8d
    REF_OF 10, 1
    xor ecx,ecx
    call .Linsert_arc
    jmp .Lnext_site
.Lstart_line:
    mov [rbx+C_NEXT],edx
    lea r11,[r12+64]
    dec edx
    mov [rbx+C_T5],edx
    mov dword ptr [rbx+C_T6],1
1:  mov r10d,[rbx+C_T6]
    mov ecx,r10d
    shl r10d,2
    xor eax,eax
    cmp qword ptr [r11+S_DX],0
    setne al
    lea r10d,[r10+rax*2]
    lea r9d,[rcx*4-4]
    xor eax,eax
    cmp qword ptr [r11-64+S_DX],0
    setne al
    lea r9d,[r9+rax*2]
    mov [rbx+C_T2],r9d
    NEW_EDGE 9, 10
    mov [rbx+C_T1],eax
    NEW_NODE
    mov r8d,[rbx+C_T2]
    mov r9d,r10d
    mov edx,[rbx+C_T1]
    xor ecx,ecx
    LINK_NODE
    inc dword ptr [rbx+C_T6]
    add r11,64
    dec dword ptr [rbx+C_T5]
    jnz 1b

.Lnext_site:
    mov eax,[rbx+C_NEXT]
    cmp eax,[rbx+C_SITE_COUNT]
    jae 1f
    shl rax,6
    movsxd rax,dword ptr [r12+rax+S_X]
    shl rax,7
    lea rdx,[rax+4]
    sub rax,4
    shl rdx,KEY_SHIFT
    shl rax,KEY_SHIFT
    or rdx,0xffffff
    mov [rbx+C_SITE_HI],rdx
    mov [rbx+C_SITE_LO],rax
    jmp .Lnext_event
1:  mov rax,[rip+.Lempty]
    mov [rbx+C_SITE_HI],rax
    mov [rbx+C_SITE_LO],rax

.p2align 6
.Lnext_event:
    cmp dword ptr [rbx+C_STRICT],0
    jne .Lstrict_top
    TOP_KEY
.Lhave_top:
    cmp rax,[rbx+C_SITE_HI]
    jg .Lsite
    cmp rax,[rbx+C_SITE_LO]
    jge .Lnear

.Lcircle:
    mov ecx,eax
    and ecx,0xffffff
    cmp dword ptr [rbx+C_STRICT],0
    jne .Lcircle_go
    mov r10,rax
    mov rax,[rip+.Lempty]
    SET_KEY
    TOP_KEY
    mov rdx,rax
    sub rdx,r10
    cmp rdx,TIE_SPAN
    jb .Ltie
.Lcircle_go:
    cmp rsi,[rbx+C_VERTEX_END]
    jae .Lsweep_full
    mov r11d,ecx
    shl r11,6
    add r11,r14
    mov ecx,[r11+E_NODE]
    mov r10d,ecx
    shl r10,5
    mov edx,[r13+r10+N_PREV]
    mov [rbx+C_T5],edx
    mov eax,[r13+r10+N_NEXT]
    mov [rbx+C_T6],eax
    shl rdx,5
    mov eax,[r11+E_A]
    mov r8d,[r11+E_B]
    mov r9d,[r11+E_C]
    mov [rsi+12],eax
    mov [rsi+16],r8d
    mov [rsi+20],r9d
    movzx eax,word ptr [r11+E_SHAPE]
    mov [rsi+24],eax
    mov eax,[r13+rdx+N_EDGE]
    mov [rsi],eax
    mov eax,[r13+r10+N_EDGE]
    mov [rsi+4],eax
    movzx eax,byte ptr [r11+E_SHAPE]
    mov r8,rsi
    sub r8,[rbx+C_VERTEX]
    shr r8,5
    mov r9,[rbx+rax*8+C_ENDS]
    mov [r9],r8d
    add r9,4
    mov [rbx+rax*8+C_ENDS],r9
    mov r11d,[r13+rdx+N_LEFT]
    mov r10d,[r13+r10+N_RIGHT]
    mov eax,r11d
    not eax
    and eax,r10d
    test eax,2
    jz 1f
    mov eax,r10d
    mov r8d,r10d
    and r8d,1
    xor r8d,1
    and eax,-4
    shl rax,4
    add rax,r12
    mov r9d,r11d
    shr r9d,2
    cmp r9d,[rax+r8*4+S_LOW]
    jne 1f
    xor r10d,1
1:  mov [r13+rdx+N_RIGHT],r10d
    mov [rbx+C_T7],r11d
    mov [rbx+C_T8],r10d
    NEW_EDGE 11, 10
    mov [rsi+8],eax
    add rsi,32
    mov edx,[rbx+C_T5]
    shl rdx,5
    mov [r13+rdx+N_EDGE],eax
    ERASE_NODE
    cmp dword ptr [rbx+C_STRICT],0
    je 1f
    push rsi
    push rsi
    call .Lheap_drop
    pop rsi
    pop rsi
    mov r11d,[rbx+C_T7]
    mov r10d,[rbx+C_T8]
1:  mov ecx,[rbx+C_T5]
    mov eax,ecx
    shl rax,5
    mov eax,[r13+rax+N_PREV]
    test eax,eax
    jz 1f
    shl rax,5
    mov r8d,[r13+rax+N_LEFT]
    mov r9d,r11d
    call .Lactivate
1:  mov ecx,[rbx+C_T6]
    test ecx,ecx
    jz .Lnext_event
    mov eax,ecx
    shl rax,5
    mov r8d,[rbx+C_T7]
    mov r9d,[rbx+C_T8]
    mov r10d,[r13+rax+N_RIGHT]
    call .Lactivate
    jmp .Lnext_event

.p2align 5
.Lstrict_top:
    mov eax,[rbx+C_HEAP_SIZE]
    test eax,eax
    mov rax,[rip+.Lempty]
    jz .Lhave_top
    mov rdx,[rbx+C_HEAP]
    mov rax,[rdx]
    mov edx,eax
    and edx,0xffffff
    shl rdx,6
    test byte ptr [r14+rdx+E_STATE],8
    jz .Lhave_top
    push rsi
    push rsi
    call .Lheap_drop
    pop rsi
    pop rsi
    jmp .Lstrict_top

.p2align 5
.Lgather:
    vpbroadcastq zmm0,rax
    mov r9,[rbx+C_TIES]
    xor ecx,ecx
    xor edx,edx
1:  cmp dword ptr [rbx+C_GROUP_VECTORS],BIG
    ja 5f
2:  mov r8d,edx
    shl r8,6
    vpcmpq k1,zmm0,[rbp+r8],5
    kmovb r8d,k1
    test r8d,r8d
    jnz 4f
3:  inc edx
    cmp edx,[rbx+C_GROUP_VECTORS]
    jb 1b
    ret
4:  tzcnt r10d,r8d
    blsr r8d,r8d
    lea r10d,[r10+rdx*8]
    mov r11d,r10d
    shl r11,6
    vpcmpq k1,zmm0,[r15+r11],5
    push r8
    shl r10d,3
    kmovb r8d,k1
6:  tzcnt r11d,r8d
    add r11d,r10d
    shl r11,6
    add r11,r14
    mov [r9+rcx*8],r11
    inc ecx
    blsr r8d,r8d
    jnz 6b
    pop r8
    test r8d,r8d
    jnz 4b
    jmp 3b
5:  mov r8,[rbx+C_SUPER]
    cmp rax,[r8+rdx*8]
    jge 2b
    jmp 3b

.p2align 5
.Lnear:
    cmp rax,[rip+.Lempty]
    je .Lsweep_done
    mov [rbx+C_ONE+8],rax
    cmp dword ptr [rbx+C_STRICT],0
    jne 1f
    mov rax,[rbx+C_SITE_HI]
    call .Lgather
    jmp 2f
1:  mov ecx,eax
    and ecx,0xffffff
    shl rcx,6
    add rcx,r14
    mov r9,[rbx+C_TIES]
    mov [r9],rcx
    mov ecx,1
2:  mov edx,[rbx+C_NEXT]
    shl rdx,6
    mov edx,[r12+rdx+S_X]
    xor r8d,r8d
    xor r10d,r10d
1:  mov r11,[r9+r8*8]
    inc r8d
    test byte ptr [r11+E_STATE],4
    jz 2f
    cmp edx,[r11+E_WALL]
    jge .Lnear_circle
    jmp 3f
2:  mov [r9+r10*8],r11
    inc r10d
3:  cmp r8d,ecx
    jb 1b
    test r10d,r10d
    jz .Lsite
    mov [rbx+C_T0],edx
    mov [rbx+C_T5],r10d
    mov r8,r9
    mov r9d,r10d
    mov r10d,4
    call .Lsettle
    vpxor xmm0,xmm0,xmm0
    vcvtsi2sd xmm0,xmm0,dword ptr [rbx+C_T0]
    mov r9,[rbx+C_TIES]
1:  mov r11,[r9]
    add r9,8
    vmovq rax,xmm0
    mov rdx,[r11+E_LOWER]
    call .Lcompare64
    cmp eax,-1
    jne .Lnear_circle
    dec dword ptr [rbx+C_T5]
    jnz 1b
    jmp .Lsite
.Lnear_circle:
    mov rax,[rbx+C_ONE+8]
    jmp .Lcircle

.p2align 5
.Ltie:
    mov ecx,r10d
    and ecx,0xffffff
    mov rax,r10
    mov [rbx+C_ONE+8],rax
    SET_KEY
    mov rax,[rbx+C_ONE+8]
    add rax,TIE_SPAN
    call .Lgather
    cmp ecx,1
    je .Ltie_single
    mov [rbx+C_T5],ecx
    mov r8,r9
    mov r9d,ecx
    mov r10d,4
    call .Lsettle
    mov ecx,[rbx+C_T5]
    mov r9,[rbx+C_TIES]
    mov rax,[r9]
    vmovsd xmm0,[rax+E_LOWER]
    mov edx,1
1:  mov rax,[r9+rdx*8]
    vminsd xmm0,xmm0,[rax+E_LOWER]
    inc edx
    cmp edx,ecx
    jb 1b
    xor r8d,r8d
    xor edx,edx
1:  mov rax,[r9+rdx*8]
    vucomisd xmm0,[rax+E_LOWER]
    jne 2f
    mov [r9+r8*8],rax
    inc r8d
2:  inc edx
    cmp edx,ecx
    jb 1b
    cmp r8d,1
    je .Ltie_single
    mov [rbx+C_T5],r8d
    mov r8,r9
    mov r9d,[rbx+C_T5]
    mov r10d,2
    call .Lsettle
    mov ecx,[rbx+C_T5]
    mov r9,[rbx+C_TIES]
    mov r8,[r9]
    vmovsd xmm0,[r8+E_Y]
    mov edx,1
    xor r10d,r10d
1:  mov rax,[r9+rdx*8]
    vmovsd xmm1,[rax+E_Y]
    vucomisd xmm1,xmm0
    ja 3f
    jne 2f
    mov r10d,1
    jmp 3f
2:  vmovapd xmm0,xmm1
    mov r8,rax
    xor r10d,r10d
3:  inc edx
    cmp edx,ecx
    jb 1b
    test r10d,r10d
    jnz .Ltie_open
    mov [r9],r8
.Ltie_single:
    mov r9,[rbx+C_TIES]
    mov rcx,[r9]
    sub rcx,r14
    shr rcx,6
    mov [rbx+C_T5],ecx
    mov rax,[rip+.Lempty]
    SET_KEY
    mov ecx,[rbx+C_T5]
    jmp .Lcircle_go
.Ltie_open:
    or dword ptr [rbx+C_TROUBLE],TROUBLE_TIE
    mov dword ptr [rbx+C_TIED],1
    jmp .Lsweep_out
.Lsweep_full:
    or dword ptr [rbx+C_TROUBLE],TROUBLE_REFUSED
    jmp .Lsweep_out

.p2align 5
.Lsite:
    mov r9d,[rbx+C_NEXT]
    mov eax,r9d
    shl rax,6
    lea r11,[r12+rax]
    shl r9d,2
    xor eax,eax
    cmp qword ptr [r11+S_DX],0
    setne al
    lea r10d,[r9+rax*2]
    test eax,eax
    jnz .Lsite_segment
    mov ecx,[r11+S_HIGH]
    test ecx,ecx
    jz .Lsite_blind
    mov eax,ecx
    shl rax,5
    mov edx,[r13+rax+N_CHAIN]
    test edx,edx
    jnz .Lsite_fan
    mov edx,[r13+rax+N_NEXT]
    mov [rbx+C_T5],edx
    mov edx,[r13+rax+N_RIGHT]
    mov [rbx+C_T6],edx
    ERASE_NODE
    mov eax,[rbx+C_T5]
    test eax,eax
    jz .Lsite_locate
    mov ecx,[rbx+C_T6]
    mov edx,eax
    shl rdx,5
    add rdx,r13
    cmp ecx,[rdx+N_LEFT]
    jne .Lsite_locate
    mov r8d,[rdx+N_PREV]
    test r8d,r8d
    jz .Lsite_locate
    shl r8,5
    add r8,r13
    xor ecx,1
    cmp ecx,[r8+N_RIGHT]
    jne .Lsite_locate
    mov ecx,[r8+N_PREV]
    mov r9d,[rdx+N_NEXT]
    mov [rbx+C_T7],ecx
    mov [rbx+C_T8],r9d
    shl rcx,5
    shl r9,5
    mov r8d,[r8+N_LEFT]
    mov edx,[rdx+N_RIGHT]
    mov ecx,[r13+rcx+N_LEFT]
    mov r9d,[r13+r9+N_RIGHT]
    cmp dword ptr [rbx+C_T7],0
    cmove ecx,r8d
    cmp dword ptr [rbx+C_T8],0
    cmove r9d,edx
    ARC_POINTERS ecx, rcx
    vmovdqa xmm4,[r12+rcx]
    vmovsd xmm3,[r12+rax+S_K0]
    ARC_POINTERS r8d, r8
    vmovdqa xmm6,[r12+r8]
    vmovhpd xmm3,xmm3,[r12+rax+S_K0]
    ARC_POINTERS edx, rdx
    vinserti128 ymm4,ymm4,[r12+rdx],1
    vmovsd xmm7,[r12+rax+S_K0]
    ARC_POINTERS r9d, r9
    vinserti128 ymm6,ymm6,[r12+r9],1
    vmovhpd xmm7,xmm7,[r12+rax+S_K0]
    vinsertf128 ymm3,ymm3,xmm7,1
    vpunpcklqdq ymm1,ymm4,ymm6
    vpunpckhqdq ymm5,ymm4,ymm6
    vpbroadcastq ymm0,[r11]
    vpsubd ymm1,ymm0,ymm1
    vpsrlq ymm4,ymm1,32
    vpsrlq ymm6,ymm5,32
    vpmuldq ymm7,ymm4,ymm5
    vpmuldq ymm8,ymm1,ymm6
    vpsubq ymm7,ymm7,ymm8
    vcvtqq2pd ymm7,ymm7
    vmulpd ymm7,ymm7,ymm3
    vpmovqd xmm8,ymm1
    vpmovqd xmm9,ymm4
    vcvtdq2pd ymm8,xmm8
    vcvtdq2pd ymm9,xmm9
    vmulpd ymm10,ymm8,ymm8
    vfmadd231pd ymm10,ymm9,ymm9
    vaddpd ymm8,ymm8,ymm8
    vxorpd ymm8,ymm8,[rip+.Lsign]{1to4}
    vdivpd ymm8,ymm10,ymm8
    vptestmq k1,ymm5,ymm5
    vmovapd ymm8{k1},ymm7
    vpermpd ymm9,ymm8,0x09
    vpermpd ymm10,ymm8,0x0c
    vsubpd xmm11,xmm9,xmm10
    vandpd xmm12,xmm9,[rip+.Labs]{1to2}
    vandpd xmm13,xmm10,[rip+.Labs]{1to2}
    vaddpd xmm12,xmm12,xmm13
    vmulpd xmm12,xmm12,[rip+.Lsure]{1to2}
    vcmppd k1,xmm11,xmm12,30
    kmovb ecx,k1
    vpxor xmm13,xmm13,xmm13
    vcmppd k1,xmm9,xmm13,17
    kmovb edx,k1
    xor r8d,r8d
    cmp dword ptr [rbx+C_T7],0
    sete r8b
    xor r9d,r9d
    cmp dword ptr [rbx+C_T8],0
    sete r9b
    lea r8d,[r8+r9*2]
    or ecx,r8d
    and ecx,edx
    mov eax,[rbx+C_T5]
    cmp ecx,3
    jne .Lsite_locate
    jmp .Lsite_insert
.Lsite_fan:
1:  mov eax,ecx
    shl rax,5
    mov edx,[r13+rax+N_NEXT]
    mov [rbx+C_T5],edx
    mov edx,[r13+rax+N_CHAIN]
    mov [rbx+C_T6],edx
    ERASE_NODE
    mov ecx,[rbx+C_T6]
    test ecx,ecx
    jnz 1b
    mov eax,[rbx+C_T5]
    jmp .Lsite_locate
.Lsite_segment:
    mov edx,[r11+S_LOW]
    mov eax,edx
    shl rax,6
    mov eax,[r12+rax+S_LOW]
    mov ecx,eax
    shl rcx,5
    shl edx,2
    cmp edx,[r13+rcx+N_LEFT]
    jne .Lsite_blind
    cmp edx,[r13+rcx+N_RIGHT]
    jbe .Lsite_locate
    mov ecx,[r13+rcx+N_PREV]
    shl rcx,5
    cmp edx,[r13+rcx+N_RIGHT]
    jne .Lsite_locate
    cmp edx,[r13+rcx+N_LEFT]
    ja .Lsite_insert
    jmp .Lsite_locate
.Lsite_blind:
    call .Lclosest
.Lsite_locate:
    call .Llocate
.Lsite_insert:
    mov ecx,eax
    mov edx,eax
    shl rdx,5
    mov eax,[r13+rdx+N_PREV]
    mov [rbx+C_T5],r10d
    mov [rbx+C_T6],ecx
    test ecx,ecx
    jz .Lsite_last
    test eax,eax
    jz .Lsite_first
    shl rax,5
    mov r8d,[r13+rax+N_LEFT]
    mov [rbx+C_T7],r8d
    mov r8d,[r13+rax+N_RIGHT]
    mov [rbx+C_T8],r8d
    mov r9d,[r13+rdx+N_LEFT]
    push r11
    push r11
    call .Linsert_arc
    mov [rsp+8],rcx
    mov r8d,[rbx+C_T7]
    mov r9d,[rbx+C_T8]
    mov r10d,[rbx+C_T5]
    call .Lactivate
.Lsite_above:
    mov ecx,[rbx+C_T6]
    mov eax,ecx
    shl rax,5
    mov r9d,[r13+rax+N_LEFT]
    mov r10d,[r13+rax+N_RIGHT]
    mov eax,[rbx+C_T5]
    mov r8d,eax
    shr eax,1
    and eax,1
    xor r8d,eax
    call .Lactivate
    pop r11
    pop rax
    jmp .Lsite_done
.Lsite_first:
    mov r8d,[r13+rdx+N_LEFT]
    mov r9d,r8d
    push r11
    push r11
    call .Linsert_arc
    mov [rsp+8],rcx
    jmp .Lsite_above
.Lsite_last:
    shl rax,5
    mov r8d,[r13+rax+N_LEFT]
    mov [rbx+C_T7],r8d
    mov r8d,[r13+rax+N_RIGHT]
    mov [rbx+C_T8],r8d
    mov r9d,r8d
    push r11
    push r11
    call .Linsert_arc
    mov [rsp+8],rcx
    mov r8d,[rbx+C_T7]
    mov r9d,[rbx+C_T8]
    mov r10d,[rbx+C_T5]
    call .Lactivate
    pop r11
    pop rax
.Lsite_done:
    mov edx,[rbx+C_NEXT]
    inc edx
    mov [rbx+C_NEXT],edx
    mov r10d,[rbx+C_T5]
    test r10d,2
    jz .Lnext_site
    cmp edx,[rbx+C_SITE_COUNT]
    jae .Lnext_site
    mov rdx,[r11]
    add r11,64
    cmp rdx,[r11]
    jne .Lnext_site
    cmp qword ptr [r11+S_DX],0
    je .Lnext_site
    add r10d,4
    jmp .Lsite_insert

.Lsweep_done:
.Lsweep_out:
    sub rdi,[rbx+C_HALF]
    shr rdi,4
    mov [rbx+C_HALF_COUNT],edi
    sub rsi,[rbx+C_VERTEX]
    shr rsi,5
    mov [rbx+C_VERTEX_COUNT],esi
    mov eax,[rbx+C_TROUBLE]
    vzeroupper
    add rsp,8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
.size av_sweep,.-av_sweep

.set H_CELL,0
.set H_VERTEX,4
.set H_NEXT,8
.set H_PREV,12
.set C_CELL_EDGE,320
.set C_VERTEX_EDGE,328
.set C_MAP,336
.set C_CELL_SOURCE,344

.section .rodata
.p2align 6
.Lids:          .quad 0x3fffffff
.Lsame_scale:   .double 5.684341886080802e-14
.Lstrides:      .quad 24,32,48,48
.Lpairs_low:    .quad 0,8,2,10,4,12,6,14
.p2align 6
.Lboost_order:  .quad 0,1,8,2,3,9,0,0
.text

.macro RECORD_POINTER n
    mov r\n\()d,[rsp+4*\n-32]
    shl r\n,5
    add r\n,rdx
.endm
.macro GATHER_FIELD y, t, o
    vmovd xmm\y,[r8+\o]
    vmovd xmm\t,[r12+\o]
    vpinsrd xmm\y,xmm\y,[r9+\o],1
    vpinsrd xmm\t,xmm\t,[r13+\o],1
    vpinsrd xmm\y,xmm\y,[r10+\o],2
    vpinsrd xmm\t,xmm\t,[r14+\o],2
    vpinsrd xmm\y,xmm\y,[r11+\o],3
    vpinsrd xmm\t,xmm\t,[r15+\o],3
    vinserti128 ymm\y,ymm\y,xmm\t,1
.endm
.macro SITE_POINTER to, rec, o
    mov \to,[\rec+\o]
    and \to,-4
.endm
.macro LOAD_SITES z, a, b, c, d, o
    SITE_POINTER eax, \a, \o
    SITE_POINTER edx, \b, \o
    shl rax,4
    shl rdx,4
    vmovdqa xmm\z,[rbp+rax]
    vinserti128 ymm\z,ymm\z,[rbp+rdx],1
    SITE_POINTER eax, \c, \o
    SITE_POINTER edx, \d, \o
    shl rax,4
    shl rdx,4
    vmovdqa xmm5,[rbp+rax]
    vinserti128 ymm5,ymm5,[rbp+rdx],1
    vinserti64x4 zmm\z,zmm\z,ymm5,1
.endm
.macro PUT_ROW row, first
    vmovdqa64 zmm4,[rip+.Lcolumn\first]
    vpermi2d zmm4,zmm0,zmm1
    vpmovsxdq zmm4,ymm4
    vmovdqa64 [rdi+(\row)*64],zmm4
.endm
.macro LOAD_POINT n, row
    LOAD_SITES 0, r8, r9, r10, r11, 12+4*\n
    LOAD_SITES 1, r12, r13, r14, r15, 12+4*\n
    PUT_ROW \row, 0
    PUT_ROW \row+1, 1
.endm
.macro LOAD_LINE n, row
    GATHER_FIELD 2, 3, 12+4*\n
    LOAD_SITES 0, r8, r9, r10, r11, 12+4*\n
    LOAD_SITES 1, r12, r13, r14, r15, 12+4*\n
    vpslld ymm2,ymm2,31
    vpmovsxdq zmm2,ymm2
    vpmovq2m k1,zmm2
    vpshufd zmm2,zmm0,0xee
    vpshufd zmm3,zmm1,0xee
    vpaddd zmm2,zmm2,zmm0
    vpaddd zmm3,zmm3,zmm1
    vpunpcklqdq zmm0,zmm0,zmm2
    vpunpcklqdq zmm1,zmm1,zmm3
    PUT_ROW \row, 0
    PUT_ROW \row+1, 1
    PUT_ROW \row+2, 2
    PUT_ROW \row+3, 3
    vmovdqa64 zmm0,[rdi+(\row)*64]
    vmovdqa64 zmm1,[rdi+(\row+1)*64]
    vmovdqa64 zmm2,[rdi+(\row+2)*64]
    vmovdqa64 zmm3,[rdi+(\row+3)*64]
    vmovdqa64 [rdi+(\row)*64]{k1},zmm2
    vmovdqa64 [rdi+(\row+1)*64]{k1},zmm3
    vmovdqa64 [rdi+(\row+2)*64]{k1},zmm0
    vmovdqa64 [rdi+(\row+3)*64]{k1},zmm1
.endm
.section .rodata
.p2align 6
.Lcolumn0:      .long 0,4,8,12,16,20,24,28,0,0,0,0,0,0,0,0
.Lcolumn1:      .long 1,5,9,13,17,21,25,29,0,0,0,0,0,0,0,0
.Lcolumn2:      .long 2,6,10,14,18,22,26,30,0,0,0,0,0,0,0,0
.Lcolumn3:      .long 3,7,11,15,19,23,27,31,0,0,0,0,0,0,0,0
.p2align 2
.Lbyte:         .long 255
.Li2:           .long 2
.text
.p2align 6
.Lload_batch:
    mov eax,-1
    shlx eax,eax,r8d
    kmovb k1,eax
    vmovdqu32 ymm16,[rsi]
    vpbroadcastd ymm16{k1},[rsi]
    vpandd ymm16,ymm16,[rip+.Lids]{1to8}
    push rbp
    push r8
    push r12
    push r13
    push r14
    push r15
    sub rsp,40
    vmovdqu32 [rsp],ymm16
    mov rdx,[rbx+C_VERTEX]
    mov rbp,[rbx+C_SITES]
    RECORD_POINTER 8
    RECORD_POINTER 9
    RECORD_POINTER 10
    RECORD_POINTER 11
    RECORD_POINTER 12
    RECORD_POINTER 13
    RECORD_POINTER 14
    RECORD_POINTER 15
    GATHER_FIELD 2, 3, 24
    vpsrld ymm2,ymm2,8
    vpcmpeqd k1,ymm2,[rip+.Li2]{1to8}
    vpmovm2q zmm2,k1
    vmovdqa64 [rdi+ROW_FLIP],zmm2
    cmp ecx,2
    jb 2f
    je 1f
    LOAD_LINE 0, 0
    LOAD_LINE 1, 4
    LOAD_LINE 2, 8
    jmp 9f
1:  LOAD_POINT 0, 0
    LOAD_LINE 1, 2
    LOAD_LINE 2, 6
    jmp 9f
2:  LOAD_POINT 0, 0
    LOAD_POINT 1, 2
    test ecx,ecx
    jz 3f
    LOAD_LINE 2, 4
    jmp 9f
3:  LOAD_POINT 2, 4
9:  add rsp,40
    pop r15
    pop r14
    pop r13
    pop r12
    pop r8
    pop rbp
    ret

.p2align 5
.Lstore_centres:
    mov rdx,[rbx+C_XY]
    vmovapd zmm0,[rdi+ROW_X]
    vmovapd zmm1,[rdi+ROW_Y]
    kmovb eax,k3
    kmovb r9d,k4
    vmovapd [rdi+ROW_L],zmm0
    xor r10d,r10d
1:  mov r11d,[rsi+r10*4]
    and r11d,0x3fffffff
    shl r11,4
    bt eax,r10d
    jnc 2f
    vmovsd xmm0,[rdi+r10*8+ROW_X]
    vmovsd [rdx+r11],xmm0
2:  bt r9d,r10d
    jnc 3f
    vmovsd xmm1,[rdi+r10*8+ROW_Y]
    vmovsd [rdx+r11+8],xmm1
3:  inc r10d
    cmp r10d,r8d
    jb 1b
    ret

.globl av_centres
.hidden av_centres
.type av_centres,@function
.p2align 6
av_centres:
    push rbp
    mov rbp,rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    and rsp,-64
    sub rsp,17*64
    mov rbx,rdi
    xor ecx,ecx
.Lcentre_shape:
    mov [rsp+16*64],ecx
    mov r12,[rbx+rcx*8+C_LISTS]
    mov r13,[rbx+rcx*8+C_ENDS]
    mov r14,r12
    mov rsi,r12
.Lcentre_quick:
    mov r8,r13
    sub r8,rsi
    jbe .Lcentre_exact
    shr r8,2
    mov eax,8
    cmp r8,rax
    cmova r8,rax
    mov rdi,rsp
    mov ecx,[rsp+16*64]
    call .Lload_batch
    vmovdqa32 [rsp+16*64+32],ymm16
    call .Lquick_shape
    mov ecx,[rsp+16*64]
    xor r9d,r9d
    cmp ecx,2
    cmovne edx,r9d
    test ecx,ecx
    jnz 1f
    mov r9d,eax
    shr r9d,16
    or eax,r9d
1:  mov [rsp+16*64+4],eax
    mov [rsp+16*64+8],edx
    vmovapd zmm0,[rsp+ROW_X]
    vmovapd zmm1,[rsp+ROW_Y]
    vunpcklpd zmm2,zmm0,zmm1
    vunpckhpd zmm3,zmm0,zmm1
    mov r10,[rbx+C_XY]
    lea r11,[rsp+16*64+32]
    .macro PUT_PAIR n, z
    mov eax,[r11+4*\n]
    shl rax,4
    .if \n/2==0
    vmovapd [r10+rax],xmm\z
    .else
    vextractf64x2 [r10+rax],zmm\z,\n/2
    .endif
    .endm
    PUT_PAIR 6, 2
    PUT_PAIR 7, 3
    PUT_PAIR 4, 2
    PUT_PAIR 5, 3
    PUT_PAIR 2, 2
    PUT_PAIR 3, 3
    PUT_PAIR 0, 2
    PUT_PAIR 1, 3
    mov eax,[rsp+16*64+4]
    mov edx,[rsp+16*64+8]
    mov ecx,-1
    bzhi ecx,ecx,r8d
    and edx,eax
    and edx,ecx
    mov r9d,eax
    shr r9d,8
    or r9d,eax
    and r9d,ecx
    andn r9d,edx,r9d
    movzx r9d,r9b
    movzx edx,dl
    kmovb k2,eax
    shr eax,8
    kmovb k3,eax
    vmovdqa ymm0,[rsp+16*64+32]
    vpbroadcastd ymm1,[rip+.Lpart_x]
    vpord ymm0{k2},ymm0,ymm1
    vpaddd ymm1,ymm1,ymm1
    vpord ymm0{k3},ymm0,ymm1
    kmovb k1,r9d
    vpcompressd ymm2{k1}{z},ymm0
    popcnt r9d,r9d
    kmovb k1,edx
    vpcompressd ymm3{k1}{z},ymm0
    popcnt edx,edx
    vmovdqu [r14],ymm2
    lea r14,[r14+r9*4]
    lea rsi,[rsi+r8*4]
    test edx,edx
    jz .Lcentre_quick
    vmovdqa [rsp+16*64+32],ymm3
    push rsi
    push rdx
    mov r8d,edx
    lea rsi,[rsp+16+16*64+32]
    lea rdi,[rsp+16]
    mov ecx,2
    call .Lcorner_batch
    pop rdx
    pop rsi
    jmp .Lcentre_quick

.Lcentre_exact:
    mov rsi,r12
1:  mov r8,r14
    sub r8,rsi
    jbe 3f
    shr r8,2
    mov eax,8
    cmp r8,rax
    cmova r8,rax
    mov rdi,rsp
    mov ecx,[rsp+16*64]
    call .Lload_batch
    vmovdqu ymm0,[rsi]
    vpmovd2m k2,ymm0
    vpslld ymm0,ymm0,1
    vpmovd2m k3,ymm0
    kmovb eax,k3
    kmovb edx,k2
    mov ecx,-1
    bzhi ecx,ecx,r8d
    and eax,ecx
    and edx,ecx
    mov [rsp+16*64+4],eax
    mov [rsp+16*64+8],edx
    mov [rsp+16*64+16],rsi
    mov [rsp+16*64+24],r8
    mov rdi,rsp
    mov ecx,[rsp+16*64]
    mov esi,3
    call .Lexact_shape
    mov ecx,[rsp+16*64+4]
    mov edx,[rsp+16*64+8]
    kmovb k3,ecx
    kmovb k4,edx
    or ecx,edx
    test ecx,eax
    jz 2f
    or dword ptr [rbx+C_TROUBLE],TROUBLE_REFUSED
2:  mov rsi,[rsp+16*64+16]
    mov r8,[rsp+16*64+24]
    mov rdi,rsp
    call .Lstore_centres
    lea rsi,[rsi+r8*4]
    jmp 1b
3:  mov ecx,[rsp+16*64]
    inc ecx
    cmp ecx,4
    jb .Lcentre_shape
    lea rsp,[rbp-40]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
.size av_centres,.-av_centres
.section .rodata
.p2align 2
.Lpart_x:       .long 0x40000000
.text

.p2align 5
.Lcorner_batch:
    call .Lload_batch
    push rbp
    mov rbp,rsp
    and rsp,-64
    sub rsp,FRAME
    lea r11,[rsp+F_scratch]
    vpbroadcastq zmm31,[rip+.Ldigit]
    vmovdqa64 zmm20,[rdi+2*64]
    vpsubq zmm20,zmm20,[rdi+4*64]
    vmovdqa64 zmm21,[rdi+3*64]
    vpsubq zmm21,zmm21,[rdi+5*64]
    vmovdqa64 zmm22,[rdi+8*64]
    vpsubq zmm22,zmm22,[rdi+6*64]
    vmovdqa64 zmm23,[rdi+9*64]
    vpsubq zmm23,zmm23,[rdi+7*64]
    vmovdqa64 zmm28,[rdi]
    vmovdqa64 zmm29,[rdi+64]
    PUT1 px, 28
    PUT1 py, 29
    CROSS 16, 22, 23, 20, 21
    PUT2 turn, 16
    vcvtqq2pd zmm0,zmm16
    SAVE turnv, 0
    push rsi
    push rdi
    push r8
    push r8
    .irp n,0,1
    .if \n==0
    .set at,F_px
    .else
    .set at,F_py
    .endif
    lea rdi,[rsp+32+F_ix]
    lea rsi,[rsp+32+F_turn]
    lea rdx,[rsp+32+at]
    call .Ltimes_2_1_2
    lea rsi,[rsp+32+F_ix]
    mov ecx,2
    call .Lvalue
    vdivpd zmm0,zmm0,[rsp+32+F_turnv]
    vmovapd [rsp+32+F_va+\n*64],zmm0
    .endr
    pop r8
    pop r8
    pop rdi
    pop rsi
    FETCH 0, va
    vmovapd [rdi+ROW_X],zmm0
    vmovapd zmm0,[rsp+F_va+64]
    vmovapd [rdi+ROW_Y],zmm0
    mov rsp,rbp
    pop rbp
    kxnorb k3,k3,k3
    kxnorb k4,k4,k4
    jmp .Lstore_centres

.macro SAME_PLACE
    shl rax,4
    shl rdx,4
    vmovapd xmm0,[r10+rax]
    vmovapd xmm1,[r10+rdx]
    vsubpd xmm2,xmm0,xmm1
    vandpd xmm2,xmm2,[rip+.Labs]{1to2}
    vandpd xmm3,xmm0,[rip+.Labs]{1to2}
    vmulpd xmm3,xmm3,[rip+.Lsame_scale]{1to2}
    vcmppd k1,xmm2,xmm3,18
    kmovb eax,k1
.endm

.p2align 5
.Lsame_exact:
    push rcx
    vmovq rax,xmm0
    vmovq rdx,xmm1
    call .Ldistance
    cmp rax,128
    ja 1f
    vpextrq rax,xmm0,1
    vpextrq rdx,xmm1,1
    call .Ldistance
    cmp rax,128
    ja 1f
    pop rcx
    stc
    ret
1:  pop rcx
    clc
    ret
.Ldistance:
    mov r8,1
    shl r8,63
    test rax,rax
    js 1f
    neg rax
    add rax,r8
1:  test rdx,rdx
    js 1f
    neg rdx
    add rdx,r8
1:  cmp rax,rdx
    jae 1f
    xchg rax,rdx
1:  sub rax,rdx
    ret

.globl av_finish
.hidden av_finish
.type av_finish,@function
.p2align 6
av_finish:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov rbx,rdi
    mov rbp,[rbx+C_HALF]
    mov r10,[rbx+C_XY]
    mov r12,[rbx+C_VERTEX_EDGE]
    mov rsi,[rbx+C_VERTEX]
    xor r13d,r13d
    xor r14d,r14d
    mov r15d,[rbx+C_VERTEX_COUNT]
    vpternlogd xmm0,xmm0,xmm0,0xff
    vmovapd [r10-16],xmm0
    vmovddup xmm6,[rip+.Labs]
    vmovddup xmm7,[rip+.Lsame_scale]
    test r15d,r15d
    jz .Llinked
.p2align 5
.Llink:
    mov eax,[rsi]
    mov ecx,[rsi+4]
    mov edx,[rsi+8]
    lea r8d,[rdx+1]
    mov [r12+r14*4],r8d
    add rsi,32
    mov edi,eax
    mov r9d,ecx
    xor edi,1
    xor r9d,1
    shl rdi,4
    shl r9,4
    mov [rbp+rdi+H_NEXT],ecx
    mov [rbp+r9+H_NEXT],r8d
    mov r11d,eax
    shl r11,4
    mov [rbp+r11+H_VERTEX],r14d
    mov [rbp+r11+H_PREV],edx
    mov r11d,ecx
    shl r11,4
    mov [rbp+r11+H_VERTEX],r14d
    xor eax,1
    mov [rbp+r11+H_PREV],eax
    xor eax,1
    shl r8,4
    mov [rbp+r8+H_VERTEX],r14d
    xor ecx,1
    mov [rbp+r8+H_PREV],ecx
    mov [rbp+r8-16+H_NEXT],eax
    movsxd rax,dword ptr [rbp+rdi+H_VERTEX]
    movsxd rdx,dword ptr [rbp+r9+H_VERTEX]
    mov ecx,r14d
    shl rcx,4
    vmovapd xmm0,[r10+rcx]
    vandpd xmm3,xmm0,xmm6
    vmulpd xmm3,xmm3,xmm7
    shl rax,4
    shl rdx,4
    vmovapd xmm1,[r10+rax]
    vsubpd xmm4,xmm1,xmm0
    vandpd xmm4,xmm4,xmm6
    vcmppd k1,xmm4,xmm3,18
    vmovapd xmm2,[r10+rdx]
    vsubpd xmm5,xmm2,xmm0
    vandpd xmm5,xmm5,xmm6
    vcmppd k2,xmm5,xmm3,18
    kmovb eax,k1
    kmovb edx,k2
    cmp eax,3
    je 2f
    cmp edx,3
    je 2f
1:  inc r14d
    cmp r14d,r15d
    jb .Llink
    jmp .Llinked
2:
    mov r13d,1
    jmp 1b
.Llinked:
    mov r15d,[rbx+C_HALF_COUNT]
    test r13d,r13d
    jnz .Lprune
.Lpruned:
    mov r8,[rbx+C_CELL_EDGE]
    mov ecx,[rbx+C_SITE_COUNT]
    vpternlogd zmm0,zmm0,zmm0,0xff
    xor eax,eax
1:  vmovdqu32 [r8+rax*4],zmm0
    add eax,16
    cmp eax,ecx
    jb 1b
    test r15d,r15d
    jz .Lfinish_out
    xor ecx,ecx
    mov rdx,rbp
1:  mov eax,[rdx+H_CELL]
    mov edi,[rdx+16+H_CELL]
    shr eax,2
    shr edi,2
    mov [r8+rax*4],ecx
    lea eax,[rcx+1]
    mov [r8+rdi*4],eax
    add rdx,32
    add ecx,2
    cmp ecx,r15d
    jb 1b
    test r13d,r13d
    jnz .Lpack_vertices
.Lpacked:
    cmp dword ptr [rbx+C_VERTEX_COUNT],0
    je .Lparallel_lines
    mov ecx,r15d
    shl rcx,4
    add rcx,rbp
    mov rdx,rbp
    vpternlogd zmm0,zmm0,zmm0,0xff
    mov eax,0x8888
    kmovw k2,eax
1:  vpcmpeqd k1{k2},zmm0,[rdx]
    kortestw k1,k1
    jnz 3f
2:  add rdx,64
    cmp rdx,rcx
    jb 1b
    jmp .Lfinish_out
3:  kmovw esi,k1
4:  tzcnt eax,esi
    shr eax,2
    shl eax,4
    lea r9,[rdx+rax]
    cmp r9,rcx
    jae .Lfinish_out
    mov eax,[r9+H_CELL]
    shr eax,2
    mov edi,[r8+rax*4]
    mov eax,edi
5:  mov r9d,eax
    shl r9,4
    mov r9d,[rbp+r9+H_PREV]
    cmp r9d,-1
    je 6f
    mov eax,r9d
    cmp eax,edi
    jne 5b
    jmp 8f
6:  mov r11d,edi
7:  mov r9d,r11d
    shl r9,4
    mov r9d,[rbp+r9+H_NEXT]
    cmp r9d,-1
    cmovne r11d,r9d
    jne 7b
    mov edi,eax
    shl rdi,4
    mov [rbp+rdi+H_PREV],r11d
    mov edi,r11d
    shl rdi,4
    mov [rbp+rdi+H_NEXT],eax
8:  blsr esi,esi
    jnz 4b
    jmp 2b

.Lparallel_lines:
    xor eax,eax
    mov [rbp+H_NEXT],eax
    mov [rbp+H_PREV],eax
    mov ecx,1
    mov edx,2
1:  cmp edx,r15d
    jae 2f
    mov eax,ecx
    shl rax,4
    mov [rbp+rax+H_NEXT],edx
    mov [rbp+rax+H_PREV],edx
    mov eax,edx
    shl rax,4
    mov [rbp+rax+H_NEXT],ecx
    mov [rbp+rax+H_PREV],ecx
    lea ecx,[rdx+1]
    add edx,2
    jmp 1b
2:  mov eax,ecx
    shl rax,4
    mov [rbp+rax+H_NEXT],ecx
    mov [rbp+rax+H_PREV],ecx

.Lfinish_out:
    mov [rbx+C_HALF_COUNT],r15d
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

.p2align 5
.Lprune:
    mov r11,[rbx+C_MAP]
    xor ecx,ecx
    xor r12d,r12d
.Lprune_next:
    mov r9d,ecx
    shl r9,4
    mov eax,[rbp+r9+H_VERTEX]
    mov edx,[rbp+r9+16+H_VERTEX]
    cmp eax,-1
    je .Lprune_keep
    cmp edx,-1
    je .Lprune_keep
    mov esi,eax
    SAME_PLACE
    cmp eax,3
    jne .Lprune_keep
    call .Lsame_exact
    jnc .Lprune_keep
    lea edi,[rcx+1]
    mov eax,edi
1:  mov edx,eax
    shl rdx,4
    mov eax,[rbp+rdx+H_PREV]
    xor eax,1
    cmp eax,edi
    je 2f
    mov edx,eax
    shl rdx,4
    mov [rbp+rdx+H_VERTEX],esi
    jmp 1b
2:
    mov r14d,[rbp+r9+16+H_NEXT]
    mov eax,[rbp+r9+H_PREV]
    mov r8d,[rbp+r9+H_NEXT]
    mov edx,[rbp+r9+16+H_PREV]
    mov edi,eax
    shl rdi,4
    mov [rbp+rdi+H_NEXT],r8d
    mov edi,r8d
    shl rdi,4
    mov [rbp+rdi+H_PREV],eax
    mov edi,r14d
    shl rdi,4
    mov [rbp+rdi+H_PREV],edx
    mov edi,edx
    shl rdi,4
    mov [rbp+rdi+H_NEXT],r14d
    mov eax,ecx
    shr eax,1
    mov dword ptr [r11+rax*4],-1
    add ecx,2
    cmp ecx,r15d
    jb .Lprune_next
    jmp .Lprune_pack
.Lprune_keep:
    mov eax,ecx
    shr eax,1
    mov [r11+rax*4],r12d
    add r12d,2
    add ecx,2
    cmp ecx,r15d
    jb .Lprune_next
.Lprune_pack:
    cmp r12d,r15d
    jne 1f
    xor r13d,r13d
    jmp .Lpruned
1:  xor ecx,ecx
    mov rdi,rbp
2:  mov eax,ecx
    shr eax,1
    cmp dword ptr [r11+rax*4],-1
    je 4f
    mov r9d,ecx
    shl r9,4
    vmovdqu ymm0,[rbp+r9]
    vmovdqu [rdi],ymm0
    .irp o,H_NEXT,H_PREV,16+H_NEXT,16+H_PREV
    mov eax,[rdi+\o]
    cmp eax,-1
    je 3f
    mov edx,eax
    and edx,1
    shr eax,1
    or edx,[r11+rax*4]
    mov [rdi+\o],edx
3:
    .endr
    add rdi,32
4:  add ecx,2
    cmp ecx,r15d
    jb 2b
    mov r15d,r12d
    jmp .Lpruned

.p2align 5
.Lpack_vertices:
    mov r12,[rbx+C_VERTEX_EDGE]
    mov ecx,[rbx+C_VERTEX_COUNT]
    vpternlogd zmm0,zmm0,zmm0,0xff
    xor eax,eax
1:  vmovdqu32 [r12+rax*4],zmm0
    add eax,16
    cmp eax,ecx
    jb 1b
    xor edx,edx
    mov rdi,rbp
1:  mov eax,[rdi+H_VERTEX]
    cmp eax,-1
    je 2f
    mov [r12+rax*4],edx
2:  add rdi,16
    inc edx
    cmp edx,r15d
    jb 1b
    xor eax,eax
    xor edx,edx
    mov r11,[rbx+C_MAP]
1:  mov edi,[r12+rax*4]
    mov [r11+rax*4],edx
    mov [r12+rdx*4],edi
    mov esi,eax
    shl rsi,4
    vmovapd xmm0,[r10+rsi]
    mov esi,edx
    shl rsi,4
    vmovapd [r10+rsi],xmm0
    xor esi,esi
    cmp edi,-1
    setne sil
    add edx,esi
    inc eax
    cmp eax,ecx
    jb 1b
    mov [rbx+C_VERTEX_COUNT],edx
    xor edx,edx
    mov rdi,rbp
1:  mov eax,[rdi+H_VERTEX]
    cmp eax,-1
    je 2f
    mov eax,[r11+rax*4]
    mov [rdi+H_VERTEX],eax
2:  add rdi,16
    inc edx
    cmp edx,r15d
    jb 1b
    jmp .Lpacked
.size av_finish,.-av_finish

.globl av_boost
.hidden av_boost
.type av_boost,@function
.p2align 6
av_boost:
    push rbx
    push rbp
    mov rbx,rdi
    vmovq xmm0,rsi
    vpinsrq xmm0,xmm0,rdx,1
    vpbroadcastq ymm1,rcx
    vpblendd ymm5,ymm0,ymm1,0xf0
    vmovdqu ymm6,[rip+.Lstrides]
    vmovdqa64 zmm29,[rip+.Lboost_order]
    vpbroadcastq zmm28,rcx
    mov r8d,[rbx+C_SITE_COUNT]
    test r8d,r8d
    jz 9f
    mov r9,[rbx+C_CELL_SOURCE]
    mov r10,[rbx+C_CELL_EDGE]
    xor eax,eax
1:  mov r11d,[r9+rax*4]
    mov edi,r11d
    shr r11d,4
    and edi,15
    mov [rsi],r11
    mov [rsi+16],rdi
    movsxd r11,dword ptr [r10+rax*4]
    xor edi,edi
    lea r11,[r11+r11*2]
    shl r11,4
    lea r11,[r11+rcx]
    cmp dword ptr [r10+rax*4],-1
    cmove r11,rdi
    mov [rsi+8],r11
    add rsi,24
    inc eax
    cmp eax,r8d
    jb 1b
    mov r8d,[rbx+C_VERTEX_COUNT]
    test r8d,r8d
    jz 2f
    mov r9,[rbx+C_XY]
    mov r10,[rbx+C_VERTEX_EDGE]
    xor eax,eax
1:  vmovapd xmm0,[r9]
    mov r11d,[r10+rax*4]
    lea r11,[r11+r11*2]
    shl r11,4
    add r11,rcx
    vmovq xmm1,r11
    vinserti128 ymm0,ymm0,xmm1,1
    vmovdqu [rdx],ymm0
    add r9,16
    add rdx,32
    inc eax
    cmp eax,r8d
    jb 1b
2:
    mov r8d,[rbx+C_HALF_COUNT]
    test r8d,r8d
    jz 9f
    mov r9,[rbx+C_HALF]
    vpternlogd ymm27,ymm27,ymm27,0xff
    mov eax,0x3f
    kmovb k2,eax
    lea r10,[rcx+48]
    mov r11,rcx
    mov edx,3
    .p2align 5
1:  .irp n,0,1
    vmovdqu xmm0,[r9+16*\n]
    vpcmpd k1,xmm0,xmm27,4
    mov eax,[r9+16*\n]
    and eax,3
    vpsrld xmm2,xmm0,2
    vpblendd xmm0,xmm0,xmm2,1
    vpmovzxdq ymm0,xmm0
    vpmuludq ymm0,ymm0,ymm6
    vpaddq ymm0{k1}{z},ymm0,ymm5
    .if \n
    vmovq xmm1,r11
    .else
    vmovq xmm1,r10
    .endif
    vpinsrq xmm1,xmm1,rax,1
    vpermt2q zmm0,zmm29,zmm1
    vmovdqu64 [r11+48*\n]{k2},zmm0
    .endr
    add r9,32
    add r11,96
    add r10,96
    sub r8d,2
    jnz 1b
9:  pop rbp
    pop rbx
    vzeroupper
    ret
.size av_boost,.-av_boost

.set C_SORT_KEYS,352
.set C_SORT_IDS,360
.set C_RANK,368
.set C_SEGMENTS,376
.set C_COUNT,384
.set C_STOPS_LOW,392
.set C_STOPS_HIGH,400
.set C_VERTEX_END,408
.set C_TIED,416
.set C_GUESS,448
.set C_BYTES,448+256
.set LEAF,16

.section .rodata
.p2align 6
.Lup8:          .quad 0,1,2,3,4,5,6,7
.Ldown8:        .quad 7,6,5,4,3,2,1,0
.Lup8d:         .long 0,1,2,3,4,5,6,7
.Ldown8d:       .long 7,6,5,4,3,2,1,0
.Lbig:          .long 0x20000000
.Lrange:        .long 0x3fffffff
.p2align 3
.Lslant:        .quad 0x80000000
.text

.p2align 4
.Lsteeper:
    push rcx
    mov r9,[rbx+C_SEGMENTS]
    shr eax,2
    shl rax,4
    shr edx,2
    shl rdx,4
    add rax,r9
    add rdx,r9
    movsxd r8,dword ptr [rax+8]
    movsxd r9,dword ptr [rax]
    sub r8,r9
    movsxd r9,dword ptr [rdx+12]
    movsxd rcx,dword ptr [rdx+4]
    sub r9,rcx
    imul r9,r8
    push r8
    movsxd r8,dword ptr [rdx+8]
    movsxd rcx,dword ptr [rdx]
    sub r8,rcx
    movsxd rcx,dword ptr [rax+12]
    movsxd rax,dword ptr [rax+4]
    sub rcx,rax
    imul rcx,r8
    pop rax
    xor rax,r8
    sub r9,rcx
    test rax,rax
    jns 1f
    neg r9
1:  pop rcx
    cmp r9,0
    jl 1f
    clc
    ret
1:  stc
    ret

.p2align 4
.Lgoes_first:
    cmp rax,r8
    jne 1f
    test eax,0x80000000
    jz 2f
    mov eax,edx
    mov edx,r9d
    jmp .Lsteeper
2:  clc
    ret
1:  ret

.macro BEFORE a, b
    mov rax,[rsi+\a*8]
    mov edx,[rdi+\a*4]
    mov r8,[rsi+\b*8]
    mov r9d,[rdi+\b*4]
    call .Lgoes_first
.endm
.macro EXCHANGE a, b
    mov rax,[rsi+\a*8]
    mov rdx,[rsi+\b*8]
    mov [rsi+\a*8],rdx
    mov [rsi+\b*8],rax
    mov eax,[rdi+\a*4]
    mov edx,[rdi+\b*4]
    mov [rdi+\a*4],edx
    mov [rdi+\b*4],eax
.endm

.p2align 6
.Lsort:
    push rbp
    mov rbp,rsp
    push r12
    push r13
    push r14
    push r15
    cmp ecx,2
    jb .Lsort_out
    xor r12d,r12d
    mov r13d,ecx
    lzcnt eax,ecx
    mov r14d,31
    sub r14d,eax
    add r14d,r14d
    push 0
    push 0
.Lsort_range:
    mov eax,r13d
    sub eax,r12d
    cmp eax,LEAF
    jle .Lsort_leaf
    test r14d,r14d
    jz .Lsort_heap
    dec r14d
    lea r10d,[r12+1]
    shr eax,1
    lea r11d,[r12+rax]
    lea r15d,[r13-1]
    BEFORE r10, r11
    jnc 2f
    BEFORE r11, r15
    jc .Lmedian_b
    BEFORE r10, r15
    jc .Lmedian_c
    jmp .Lmedian_a
2:  BEFORE r10, r15
    jc .Lmedian_a
    BEFORE r11, r15
    jc .Lmedian_c
.Lmedian_b:
    EXCHANGE r12, r11
    jmp 3f
.Lmedian_c:
    EXCHANGE r12, r15
    jmp 3f
.Lmedian_a:
    EXCHANGE r12, r10
3:
    vpbroadcastq zmm0,[rsi+r12*8]
    mov rax,[rsi+r12*8]
    vpternlogq zmm1,zmm1,zmm1,0xff
    test eax,0x80000000
    jz 4f
    vmovdqa64 zmm1,zmm0
4:  vmovdqa64 zmm5,[rip+.Ldown8]
    mov r8,[rbx+C_STOPS_LOW]
    mov r9,[rbx+C_STOPS_HIGH]
    lea eax,[r12+1]
    vpbroadcastd ymm2,eax
    vpaddd ymm2,ymm2,[rip+.Lup8d]
    lea edx,[r13-8]
    vpbroadcastd ymm3,edx
    vpaddd ymm3,ymm3,[rip+.Ldown8d]
    mov r11d,8
    vpbroadcastd ymm4,r11d
    mov r10d,r13d
    sub r10d,eax
    mov ecx,0xff
5:  cmp r10d,8
    jae 6f
    bzhi ecx,ecx,r10d
6:  kmovb k1,ecx
    kmovb k2,ecx
    vmovdqu64 zmm6{k1}{z},[rsi+rax*8]
    vpcmpuq k1{k1},zmm6,zmm0,5
    vpcmpeqq k3,zmm6,zmm1
    movsxd r11,edx
    vpermq zmm7,zmm5,[rsi+r11*8]
    vpcmpuq k2{k2},zmm7,zmm0,2
    vpcmpeqq k4{k2},zmm7,zmm1
    kortestb k3,k4
    jnz .Lsort_equal
.Lsort_counted:
    vpcompressd ymm6{k1}{z},ymm2
    vpcompressd ymm7{k2}{z},ymm3
    vmovdqu [r8],ymm6
    vmovdqu [r9],ymm7
    kmovb r11d,k1
    popcnt r11d,r11d
    lea r8,[r8+r11*4]
    kmovb r11d,k2
    popcnt r11d,r11d
    lea r9,[r9+r11*4]
    vpaddd ymm2,ymm2,ymm4
    vpsubd ymm3,ymm3,ymm4
    add eax,8
    sub edx,8
    sub r10d,8
    ja 5b
    mov dword ptr [r8],0x7fffffff
    mov dword ptr [r9],-1
    mov r8,[rbx+C_STOPS_LOW]
    mov r9,[rbx+C_STOPS_HIGH]
    mov eax,[r8]
    mov edx,[r9]
    mov r11d,0x7fffffff
    cmp eax,edx
    jge 8f
7:  mov r10,[rsi+rax*8]
    mov rcx,[rsi+rdx*8]
    mov [rsi+rax*8],rcx
    mov [rsi+rdx*8],r10
    mov r10d,[rdi+rax*4]
    mov ecx,[rdi+rdx*4]
    mov [rdi+rax*4],ecx
    mov [rdi+rdx*4],r10d
    mov r11d,edx
    add r8,4
    add r9,4
    mov eax,[r8]
    mov edx,[r9]
    cmp eax,edx
    jl 7b
8:  cmp eax,r11d
    cmovg eax,r11d
    mov r15d,eax
    mov edx,r13d
    sub edx,eax
    cmp edx,1
    jle 9f
    shl r13,32
    or r13,r15
    push r13
    push r14
9:  mov r13d,r15d
    jmp .Lsort_range

.p2align 4
.Lsort_equal:
    push rax
    push rdx
    push r8
    push r9
    push r10
    kmovb r10d,k3
    mov r11d,eax
1:  test r10d,r10d
    jz 2f
    tzcnt ecx,r10d
    btr r10d,ecx
    lea eax,[r11+rcx]
    cmp eax,r13d
    jae 1b
    mov eax,[rdi+rax*4]
    mov edx,[rdi+r12*4]
    call .Lsteeper
    jnc 1b
    kmovb eax,k1
    btr eax,ecx
    kmovb k1,eax
    jmp 1b
2:  kmovb r10d,k4
    mov r11d,[rsp+24]
3:  test r10d,r10d
    jz 4f
    tzcnt ecx,r10d
    btr r10d,ecx
    lea eax,[r11+7]
    sub eax,ecx
    mov edx,[rdi+rax*4]
    mov eax,[rdi+r12*4]
    call .Lsteeper
    jnc 3b
    kmovb eax,k2
    btr eax,ecx
    kmovb k2,eax
    jmp 3b
4:  pop r10
    pop r9
    pop r8
    pop rdx
    pop rax
    mov ecx,0xff
    jmp .Lsort_counted

.p2align 5
.Lsort_leaf:
    cmp eax,2
    jb .Lsort_pop
    mov ecx,-1
    bzhi ecx,ecx,eax
    kmovw k1,ecx
    vpternlogq zmm2,zmm2,zmm2,0xff
    vpternlogq zmm3,zmm3,zmm3,0xff
    vmovdqu64 zmm2{k1},[rsi+r12*8]
    kshiftrw k2,k1,8
    vmovdqu64 zmm3{k2},[rsi+r12*8+64]
    vmovdqu32 zmm4{k1}{z},[rdi+r12*4]
    mov r10d,1
    lea r11,[rsi+r12*8]
    xor r15d,r15d
    sub rsp,192
1:  vpbroadcastq zmm0,[r11]
    vpcmpuq k1,zmm2,zmm0,1
    vpcmpuq k2,zmm3,zmm0,1
    vpcmpeqq k3,zmm2,zmm0
    vpcmpeqq k4,zmm3,zmm0
    kunpckbw k1,k2,k1
    kunpckbw k3,k4,k3
    kmovw edx,k1
    kmovw ecx,k3
    lea r8d,[r10-1]
    and r8d,ecx
    or edx,r8d
    popcnt edx,edx
    mov [rsp+r15*4],edx
    xor ecx,r10d
    jz 2f
    test byte ptr [r11+3],0x80
    jnz .Lleaf_insert
2:  add r11,8
    add r10d,r10d
    inc r15d
    cmp r15d,eax
    jb 1b
    vmovdqu64 [rsp+64],zmm2
    vmovdqu64 [rsp+128],zmm3
    lea r11,[rsi+r12*8]
    lea r10,[rdi+r12*4]
    xor r15d,r15d
3:  mov edx,[rsp+r15*4]
    mov r8,[rsp+r15*8+64]
    mov [r11+rdx*8],r8
    inc r15d
    cmp r15d,eax
    jb 3b
    vmovdqu64 [rsp+64],zmm4
    xor r15d,r15d
3:  mov edx,[rsp+r15*4]
    mov r8d,[rsp+r15*4+64]
    mov [r10+rdx*4],r8d
    inc r15d
    cmp r15d,eax
    jb 3b
    add rsp,192
.Lsort_pop:
    pop r14
    pop r13
    mov r12d,r13d
    shr r13,32
    test r13d,r13d
    jnz .Lsort_range
.Lsort_out:
    lea rsp,[rbp-32]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    ret

.Lleaf_insert:
    add rsp,192
    lea r10d,[r12+1]
1:  cmp r10d,r13d
    jae .Lsort_pop
    mov rcx,[rsi+r10*8]
    mov r15d,[rdi+r10*4]
    mov r11d,r10d
2:  cmp r11d,r12d
    je 3f
    mov rax,rcx
    mov edx,r15d
    mov r8,[rsi+r11*8-8]
    mov r9d,[rdi+r11*4-4]
    call .Lgoes_first
    jnc 3f
    mov r8,[rsi+r11*8-8]
    mov r9d,[rdi+r11*4-4]
    mov [rsi+r11*8],r8
    mov [rdi+r11*4],r9d
    dec r11d
    jmp 2b
3:  mov [rsi+r11*8],rcx
    mov [rdi+r11*4],r15d
    inc r10d
    jmp 1b

.Lsort_heap:
    push r14
    sub rsp,24
    lea r14,[rsi+r12*8]
    lea r15,[rdi+r12*4]
    mov [rsp],eax
    sub eax,2
    shr eax,1
    mov [rsp+4],eax
1:  mov r10d,[rsp+4]
    mov rcx,[r14+r10*8]
    mov r11d,[r15+r10*4]
    mov [rsp+8],rcx
    mov [rsp+16],r11d
    mov ecx,[rsp]
    call .Lheap_adjust
    sub dword ptr [rsp+4],1
    jnc 1b
2:  mov ecx,[rsp]
    cmp ecx,2
    jb 3f
    dec ecx
    mov [rsp],ecx
    mov rax,[r14+rcx*8]
    mov [rsp+8],rax
    mov eax,[r15+rcx*4]
    mov [rsp+16],eax
    mov rax,[r14]
    mov [r14+rcx*8],rax
    mov eax,[r15]
    mov [r15+rcx*4],eax
    xor r10d,r10d
    call .Lheap_adjust
    jmp 2b
3:  add rsp,24
    pop r14
    jmp .Lsort_pop
.Lheap_adjust:
    mov [rsp+28],r10d
1:  lea r11d,[r10*2+2]
    cmp r11d,ecx
    jge 2f
    mov rax,[r14+r11*8]
    mov edx,[r15+r11*4]
    mov r8,[r14+r11*8-8]
    mov r9d,[r15+r11*4-4]
    call .Lgoes_first
    sbb r11d,0
    call .Lheap_copy
    jmp 1b
2:  jne 3f
    dec r11d
    call .Lheap_copy
3:
    cmp r10d,[rsp+28]
    jle 4f
    lea r11d,[r10-1]
    shr r11d,1
    mov rax,[r14+r11*8]
    mov edx,[r15+r11*4]
    mov r8,[rsp+16]
    mov r9d,[rsp+24]
    call .Lgoes_first
    jnc 4f
    call .Lheap_copy
    jmp 3b
4:  mov rax,[rsp+16]
    mov [r14+r10*8],rax
    mov eax,[rsp+24]
    mov [r15+r10*4],eax
    ret
.Lheap_copy:
    mov rax,[r14+r11*8]
    mov [r14+r10*8],rax
    mov eax,[r15+r11*4]
    mov [r15+r10*4],eax
    mov r10d,r11d
    ret

.section .rodata
.p2align 6
.Lput_first:    .quad 0,1,8,2,3,10,4,5
.Lput_second:   .quad 12,6,7,14,0,0,0,0
.Lids_first:    .long 0,1,2,4,5,6,8,9,10,12,13,14,0,0,0,0
.Lsixteen:      .long 16
.text

.p2align 6
.Lsites:
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov r12,[rbx+C_SEGMENTS]
    mov r13d,[rbx+C_COUNT]
    mov rsi,[rbx+C_SORT_KEYS]
    mov rdi,[rbx+C_SORT_IDS]
    vpbroadcastd zmm20,[rip+.Lbig]
    vpbroadcastd zmm21,[rip+.Lrange]
    vmovdqa32 zmm22,[rip+.Lids_first]
    vpbroadcastd zmm23,[rip+.Lsixteen]
    vmovdqa64 zmm24,[rip+.Lput_first]
    vmovdqa64 zmm25,[rip+.Lput_second]
    vpbroadcastq zmm26,[rip+.Lslant]
    vpbroadcastq zmm27,[rip+.Li1]
    vpxorq zmm28,zmm28,zmm28
    mov eax,0x5555
    kmovw k3,eax
    mov ecx,0xffff
    mov edx,r13d
1:  lea eax,[rdx*4]
    cmp edx,4
    jae 2f
    bzhi ecx,ecx,eax
2:  kmovw k1,ecx
    vmovdqu32 zmm0{k1}{z},[r12]
    vpaddd zmm1,zmm0,zmm20
    vpandnd zmm2,zmm21,zmm1
    vporq zmm28,zmm28,zmm2
    vpshufd zmm1,zmm1,0xb1
    vpaddd zmm1{k3},zmm1,zmm1
    vpshufd zmm2,zmm1,0x4e
    vpminuq zmm3,zmm1,zmm2
    vpxorq zmm4,zmm1,zmm2
    vpsrlq zmm5,zmm4,32
    vptestmq k4,zmm5,zmm5
    vptestmq k5,zmm4,zmm4
    kandnb k5,k4,k5
    vporq zmm3{k4},zmm3,zmm26
    vporq zmm3{k5},zmm3,zmm27
    vmovdqa64 zmm4,zmm1
    vpermt2q zmm4,zmm24,zmm3
    vpermt2q zmm1,zmm25,zmm3
    vmovdqu64 [rsi],zmm4
    vmovdqu64 [rsi+64],zmm1
    vmovdqu32 [rdi],zmm22
    vpaddd zmm22,zmm22,zmm23
    add r12,64
    add rsi,96
    add rdi,48
    sub edx,4
    ja 1b
    vptestmq k1,zmm28,zmm28
    kortestb k1,k1
    mov eax,8
    jnz .Lsites_out
    mov rsi,[rbx+C_SORT_KEYS]
    mov rdi,[rbx+C_SORT_IDS]
    lea ecx,[r13+r13*2]
    call .Lsort

    mov r8,[rbx+C_RANK]
    lea ecx,[r13+r13*2]
    mov r9,-1
    xor r10d,r10d
    xor r11d,r11d
    mov r15d,0x80000001
.p2align 4
1:  mov rax,[rsi+r11*8]
    mov edx,[rdi+r11*4]
    xor r14d,r14d
    cmp rax,r9
    setne r14b
    je 3f
2:  mov r9,rax
    mov [rdi+r10*4],edx
    add r10d,r14d
    lea r14d,[r10-1]
    mov [r8+rdx*4],r14d
    inc r11d
    cmp r11d,ecx
    jb 1b
    jmp 4f
3:  test eax,r15d
    jz 2b
    push rcx
    push r8
    push rax
    mov r8,[rbx+C_SEGMENTS]
    mov eax,edx
    shr eax,2
    shl rax,4
    mov ecx,[rdi+r10*4-4]
    shr ecx,2
    shl rcx,4
    vmovdqu xmm0,[r8+rax]
    vmovdqu xmm1,[r8+rcx]
    vpshufd xmm2,xmm1,0x4e
    vpcmpeqd xmm1,xmm1,xmm0
    vpcmpeqd xmm2,xmm2,xmm0
    vpmovmskb eax,xmm1
    vpmovmskb ecx,xmm2
    xor r14d,r14d
    cmp eax,0xffff
    je 5f
    cmp ecx,0xffff
    setne r14b
5:  pop rax
    pop r8
    pop rcx
    jmp 2b
4:  mov [rbx+C_SITE_COUNT],r10d

    mov r12,[rbx+C_SEGMENTS]
    mov r14,[rbx+C_SITES]
    mov r15,[rbx+C_CELL_SOURCE]
    mov rbp,[rbx+C_STOPS_LOW]
    xor ecx,ecx
.p2align 4
1:  mov eax,[rdi+rcx*4]
    mov edx,eax
    shr eax,2
    and edx,3
    mov r9d,eax
    shl r9d,4
    shl rax,4
    add rax,r12
    cmp edx,2
    je 2f
    lea r11d,[r9+rdx+1]
    vmovq xmm0,[rax+rdx*8]
    vmovdqa64 [r14],zmm0
    mov [r15+rcx*4],r11d
    add r14,64
    inc ecx
    cmp ecx,r10d
    jb 1b
    jmp 4f
2:  vmovdqu xmm0,[rax]
    mov r11d,[rax]
    mov edx,[rax+8]
    cmp r11d,edx
    jne 3f
    mov r11d,[rax+4]
    mov edx,[rax+12]
    cmp r11d,edx
3:  setl dl
    movzx edx,dl
    vpshufd xmm1,xmm0,0x4e
    test edx,edx
    jnz 3f
    vmovdqa xmm2,xmm0
    vmovdqa xmm0,xmm1
    vmovdqa xmm1,xmm2
3:  vpsubd xmm1,xmm1,xmm0
    vpunpcklqdq xmm0,xmm0,xmm1
    lea r11d,[r9+9]
    sub r11d,edx
    mov [r15+rcx*4],r11d
    vmovdqa64 [r14],zmm0
    cmp qword ptr [r14+S_DX],0
    je 3f
    shr r9d,2
    lea r9,[r8+r9*4]
    xor edx,1
    mov eax,[r9+rdx*4]
    mov [r14+S_LOW],eax
    xor edx,1
    mov eax,[r9+rdx*4]
    mov [r14+S_HIGH],eax
    mov [rbp],ecx
    add rbp,4
3:  add r14,64
    inc ecx
    cmp ecx,r10d
    jb 1b
4:
    mov rsi,[rbx+C_STOPS_LOW]
    mov r14,[rbx+C_SITES]
    sub rbp,rsi
    shr rbp,2
    jz 9f
    vbroadcastsd zmm31,[rip+.Lone]
    vpxorq zmm30,zmm30,zmm30
    vpbroadcastq zmm29,[rip+.Lsign]
1:  mov ecx,8
    cmp rbp,rcx
    jae 2f
    mov eax,[rsi+rbp*4-4]
    vpbroadcastd ymm0,eax
    vmovdqu [rsi+rbp*4],ymm0
2:  vmovdqu ymm1,[rsi]
    vpslld ymm1,ymm1,3
    kxnorb k1,k1,k1
    vpgatherdq zmm2{k1},[r14+ymm1*8+S_DX]
    vpmovqd ymm3,zmm2
    vpsrlq zmm2,zmm2,32
    vpmovqd ymm2,zmm2
    vcvtdq2pd zmm0,ymm3
    vcvtdq2pd zmm1,ymm2
    vmulpd zmm2,zmm0,zmm0
    vmulpd zmm3,zmm1,zmm1
    vaddpd zmm3,zmm2,zmm3
    vsqrtpd zmm3,zmm3
    vdivpd zmm4,zmm31,zmm3
    vmulpd zmm5,zmm1,zmm4
    vxorpd zmm6,zmm0,zmm29
    vmulpd zmm6,zmm6,zmm4
    vaddpd zmm7,zmm3,zmm1
    vsubpd zmm8,zmm3,zmm1
    vcmppd k2,zmm1,zmm30,29
    vcmppd k3,zmm1,zmm30,18
    vmovapd zmm9,zmm8
    vmovapd zmm9{k2},zmm31
    vmovapd zmm10,zmm2
    vmovapd zmm10{k2},zmm7
    vdivpd zmm9,zmm9,zmm10
    vmovapd zmm11,zmm7
    vmovapd zmm11{k3},zmm31
    vmovapd zmm10,zmm2
    vmovapd zmm10{k3},zmm8
    vdivpd zmm11,zmm11,zmm10
    vxorpd zmm11,zmm11,zmm29
    vcmppd k1,zmm0,zmm30,0
    vxorpd zmm11{k1},zmm9,zmm29
    vunpcklpd zmm12,zmm5,zmm6
    vunpckhpd zmm13,zmm5,zmm6
    vunpcklpd zmm14,zmm4,zmm9
    vunpckhpd zmm15,zmm4,zmm9
    .macro PUT_LINE n, z, w
    mov eax,[rsi+4*\n]
    shl rax,6
    .if \n/2==0
    vmovupd [r14+rax+16],xmm\z
    vmovupd [r14+rax+32],xmm\w
    .if \n==0
    vmovlpd [r14+rax+48],xmm11
    .else
    vmovhpd [r14+rax+48],xmm11
    .endif
    .else
    vextractf64x2 [r14+rax+16],zmm\z,\n/2
    vextractf64x2 [r14+rax+32],zmm\w,\n/2
    vextractf64x2 xmm0,zmm11,\n/2
    .if (\n-(\n/2)*2)
    vmovhpd [r14+rax+48],xmm0
    .else
    vmovlpd [r14+rax+48],xmm0
    .endif
    .endif
    .endm
    PUT_LINE 0, 12, 14
    PUT_LINE 1, 13, 15
    PUT_LINE 2, 12, 14
    PUT_LINE 3, 13, 15
    PUT_LINE 4, 12, 14
    PUT_LINE 5, 13, 15
    PUT_LINE 6, 12, 14
    PUT_LINE 7, 13, 15
    add rsi,32
    sub rbp,8
    ja 1b
9:  xor eax,eax
.Lsites_out:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    ret

.macro TAKE field, per, extra
    mov [rbx+\field],rax
    imul rcx,rdx,\per
    lea rax,[rax+rcx+(\extra+127)/64*64]
    and rax,-64
.endm

.globl av_arena_bytes
.type av_arena_bytes,@function
.p2align 4
av_arena_bytes:
    lea rax,[rdi+8]
    imul rax,rax,2912
    add rax,8192
    ret
.size av_arena_bytes,.-av_arena_bytes

.globl av_build
.type av_build,@function
.p2align 6
av_build:
    push rbx
    push rbp
    push r12
    sub rsp,16
    mov r12,rcx
    lea rbx,[rdx+63]
    and rbx,-64
    mov [rbx+C_SEGMENTS],rdi
    mov [rbx+C_COUNT],esi
    mov eax,16
    cmp esi,800000
    ja .Lbuild_out
    lea edx,[rsi+8]
    lea rax,[rbx+C_BYTES+63]
    and rax,-64
    TAKE C_KEYS, 64, 64
    TAKE C_GROUPS, 8, 128
    TAKE C_SUPER, 1, 256
    TAKE C_NODEY, 32, 64
    TAKE C_NODES, 256, 0
    TAKE C_TIES, 64, 0
    TAKE C_SITES, 192, 0
    TAKE C_SORT_KEYS, 24, 192
    add qword ptr [rbx+C_SORT_KEYS],64
    TAKE C_SORT_IDS, 12, 64
    TAKE C_RANK, 16, 0
    TAKE C_STOPS_LOW, 12, 64
    TAKE C_STOPS_HIGH, 12, 64
    TAKE C_CELL_SOURCE, 12, 64
    TAKE C_VERTEX, 192, 0
    TAKE C_XY, 96, 64
    add qword ptr [rbx+C_XY],32
    TAKE C_HALF, 288, 64
    TAKE C_LISTS, 24, 64
    TAKE C_LISTS+8, 24, 64
    TAKE C_LISTS+16, 24, 64
    TAKE C_LISTS+24, 24, 64
    TAKE C_CELL_EDGE, 12, 64
    TAKE C_VERTEX_EDGE, 24, 64
    TAKE C_MAP, 36, 64
    TAKE C_EVENTS, 1280, 0
    TAKE C_HEAP, 160, 0
    xor eax,eax
    mov [rbx+C_SITE_COUNT],eax
    mov [rbx+C_VERTEX_COUNT],eax
    mov [rbx+C_HALF_COUNT],eax
    mov [rbx+C_TIED],eax
    movzx edx,sil
    movzx edx,byte ptr [rbx+rdx+C_GUESS]
    and edx,1
    mov [rbx+C_STRICT],edx
    lea rax,[rsi+8]
    imul rax,rax,192
    add rax,[rbx+C_VERTEX]
    mov [rbx+C_VERTEX_END],rax
    test esi,esi
    jz .Lbuild_result
    call .Lsites
    test eax,eax
    jnz .Lbuild_out
    mov rdi,rbx
    call av_sweep
    test eax,TROUBLE_TIE
    jz 3f
    mov rdx,[rbx+C_SITES]
    mov ecx,[rbx+C_SITE_COUNT]
    xor eax,eax
1:  cmp qword ptr [rdx+S_DX],0
    jne 2f
    mov [rdx+S_LOW],rax
2:  add rdx,64
    dec ecx
    jnz 1b
    mov dword ptr [rbx+C_STRICT],1
    mov rdi,rbx
    call av_sweep
3:  mov edx,[rbx+C_COUNT]
    movzx edx,dl
    mov ecx,[rbx+C_TIED]
    mov [rbx+rdx+C_GUESS],cl
    test eax,eax
    jnz .Lbuild_out
    mov rdi,rbx
    call av_centres
    mov eax,[rbx+C_TROUBLE]
    test eax,eax
    jnz .Lbuild_out
    mov rdi,rbx
    call av_finish
.Lbuild_result:
    mov eax,[rbx+C_SITE_COUNT]
    mov [r12],eax
    mov eax,[rbx+C_VERTEX_COUNT]
    mov [r12+4],eax
    mov eax,[rbx+C_HALF_COUNT]
    mov [r12+8],eax
    mov eax,[rbx+C_STRICT]
    mov [r12+12],eax
    mov rax,[rbx+C_CELL_SOURCE]
    mov [r12+16],rax
    mov rax,[rbx+C_CELL_EDGE]
    mov [r12+24],rax
    mov rax,[rbx+C_XY]
    mov [r12+32],rax
    mov rax,[rbx+C_VERTEX_EDGE]
    mov [r12+40],rax
    mov rax,[rbx+C_HALF]
    mov [r12+48],rax
    mov [r12+56],rbx
    xor eax,eax
.Lbuild_out:
    vzeroupper
    add rsp,16
    pop r12
    pop rbp
    pop rbx
    ret
.size av_build,.-av_build

.globl av_export_boost
.type av_export_boost,@function
.p2align 4
av_export_boost:
    mov rdi,[rdi+56]
    jmp av_boost
.size av_export_boost,.-av_export_boost

.noaltmacro
.section .note.GNU-stack,"",@progbits
#endif
