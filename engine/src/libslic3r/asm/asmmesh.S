#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix

.set C_VERTS,    0
.set C_IDX,      8
.set C_EID,      16
.set C_NV,       24
.set C_NT,       32
.set C_ZS,       40
.set C_ZBASE,    56
.set C_ZINV,     60
.set C_CELLMAX,  64
.set C_ZMIN,     68
.set C_ZMAX,     72
.set C_IDENT,    76
.set C_LUT,      80
.set C_CODE,     88
.set C_TRICODE,  96
.set C_TRIMASK,  104
.set C_HIST,     112
.set C_CURSOR,   120

.set REC,        56
.set AHEAD,      640
.set LONG,       4

.section .rodata
.balign 64
split_a0: .long 0,3,6,9,12,15,18,21,24,27,30,0,0,0,0,0
split_b0: .long 0,1,2,3,4,5,6,7,8,9,10,17,20,23,26,29
split_a1: .long 1,4,7,10,13,16,19,22,25,28,31,0,0,0,0,0
split_b1: .long 0,1,2,3,4,5,6,7,8,9,10,18,21,24,27,30
split_a2: .long 2,5,8,11,14,17,20,23,26,29,0,0,0,0,0,0
split_b2: .long 0,1,2,3,4,5,6,7,8,9,16,19,22,25,28,31
edges_02: .long -1,-1,0,16,-1,-1,2,18,-1,-1,4,20,-1,-1,6,22
edges_13: .long -1,-1,1,17,-1,-1,3,19,-1,-1,5,21,-1,-1,7,23
edges_8a: .long -1,-1,8,24,-1,-1,10,26,-1,-1,12,28,-1,-1,14,30
edges_9b: .long -1,-1,9,25,-1,-1,11,27,-1,-1,13,29,-1,-1,15,31
ids_02:   .long 0,16,0,0,2,18,0,0,4,20,0,0,6,22,0,0
ids_13:   .long 1,17,0,0,3,19,0,0,5,21,0,0,7,23,0,0
ids_8a:   .long 8,24,0,0,10,26,0,0,12,28,0,0,14,30,0,0
ids_9b:   .long 9,25,0,0,11,27,0,0,13,29,0,0,15,31,0,0
row_0:    .quad 0,1,4,5,8,9,0,0
row_1:    .quad 2,3,6,7,10,11,0,0
row_2:    .quad 0,1,4,5,12,13,0,0
row_3:    .quad 2,3,6,7,14,15,0,0
rows_ab:  .quad 0,1,4,5,8,9,0,0
          .quad 2,3,6,7,10,11,0,0
          .quad 0,1,4,5,12,13,0,0
          .quad 2,3,6,7,14,15,0,0
rows_ba:  .quad 4,5,0,1,8,9,0,0
          .quad 6,7,2,3,10,11,0,0
          .quad 4,5,0,1,12,13,0,0
          .quad 6,7,2,3,14,15,0,0
zip_lo:   .long 0,16,1,17,2,18,3,19,4,20,5,21,6,22,7,23
zip_hi:   .long 8,24,9,25,10,26,11,27,12,28,13,29,14,30,15,31
iota_d:   .long 0,1,2,3,4,5,6,7
half_pd:  .double 0.5
pos_inf:  .long 0x7f800000
neg_inf:  .long 0xff800000
one_d:    .long 1
span_d:   .long 32
third_d:  .long 0xaaaaaaab
long_d:   .long LONG - 1
swap_d:   .long rows_ba - rows_ab
eight_d:  .long 8

.text

.macro SPLIT3 a, b, c, z0, z1, z2
    vmovdqa32   \a, zmm16
    vmovdqa32   \b, zmm18
    vmovdqa32   \c, zmm20
    vpermi2d    \a, \z0, \z1
    vpermi2d    \b, \z0, \z1
    vpermi2d    \c, \z0, \z1
    vpermt2d    \a, zmm17, \z2
    vpermt2d    \b, zmm19, \z2
    vpermt2d    \c, zmm21, \z2
.endm

.macro SPLIT3_CONSTANTS
    vmovdqa32   zmm16, [rip + split_a0]
    vmovdqa32   zmm17, [rip + split_b0]
    vmovdqa32   zmm18, [rip + split_a1]
    vmovdqa32   zmm19, [rip + split_b1]
    vmovdqa32   zmm20, [rip + split_a2]
    vmovdqa32   zmm21, [rip + split_b2]
.endm

.macro COPY_TAIL src, dst, count
    mov         rax, -1
    lea         ecx, [\count + \count * 2]
    bzhi        rax, rax, rcx
    kmovq       k1, rax
    kshiftrq    k2, k1, 16
    kshiftrq    k3, k1, 32
    vmovdqu32   zmm0{k1}{z}, [\src]
    vmovdqu32   zmm1{k2}{z}, [\src + 64]
    vmovdqu32   zmm2{k3}{z}, [\src + 128]
    vmovdqu32   [\dst], zmm0
    vmovdqu32   [\dst + 64], zmm1
    vmovdqu32   [\dst + 128], zmm2
.endm

.macro VERTEX_BODY ident
    vmovups     zmm0, [rsi]
    vmovaps     zmm3, zmm20
    vpermi2ps   zmm3, zmm0, [rsi + 64]
    vpermt2ps   zmm3, zmm21, [rsi + 128]
    vminps      zmm28, zmm28, zmm3
    vmaxps      zmm29, zmm29, zmm3
    vsubps      zmm4, zmm3, zmm24
    vmulps      zmm4, zmm4, zmm25
    vmaxps      zmm4, zmm4, zmm27
    vminps      zmm4, zmm4, zmm26
    vcvttps2dq  zmm5, zmm4
.if \ident == 0
    kxnorw      k1, k1, k1
    vpxord      zmm6, zmm6, zmm6
    vpgatherdd  zmm6{k1}, [r8 + zmm5 * 4]
    vmovdqa32   zmm5, zmm6
.endif
    kxnorw      k2, k2, k2
    vxorps      xmm7, xmm7, xmm7
    vgatherdps  zmm7{k2}, [r9 + zmm5 * 4]
    vcmpleps    k3, zmm7, zmm3
    vcmpeqps    k4, zmm7, zmm3
    vpaddd      zmm5{k3}, zmm5, zmm30
    vpaddd      zmm5, zmm5, zmm5
    vpord       zmm5{k4}, zmm5, zmm30
.endm

.globl am_layer_codes
.hidden am_layer_codes
.type am_layer_codes, @function
.balign 64
am_layer_codes:
    push        rbp
    mov         rbp, rsp
    sub         rsp, 320
    and         rsp, -64
    mov         rsi, [rdi + C_VERTS]
    mov         r8,  [rdi + C_LUT]
    mov         r9,  [rdi + C_ZS]
    mov         r10, [rdi + C_CODE]
    mov         r11, [rdi + C_NV]
    vmovdqa32   zmm20, [rip + split_a2]
    vmovdqa32   zmm21, [rip + split_b2]
    vbroadcastss zmm24, [rdi + C_ZBASE]
    vbroadcastss zmm25, [rdi + C_ZINV]
    vbroadcastss zmm26, [rdi + C_CELLMAX]
    vxorps      xmm27, xmm27, xmm27
    vbroadcastss zmm28, [rip + pos_inf]
    vbroadcastss zmm29, [rip + neg_inf]
    vpbroadcastd zmm30, [rip + one_d]
    mov         edx, r11d
    and         edx, 15
    shr         r11, 4
    jz          .Lv_tail
    cmp         dword ptr [rdi + C_IDENT], 0
    jne         .Lv_ident
    .balign 32
.Lv_table:
    VERTEX_BODY 0
    vmovdqu32   [r10], zmm5
    add         rsi, 192
    add         r10, 64
    dec         r11
    jnz         .Lv_table
    jmp         .Lv_tail
    .balign 32
.Lv_ident:
    VERTEX_BODY 1
    vmovdqu32   [r10], zmm5
    add         rsi, 192
    add         r10, 64
    dec         r11
    jnz         .Lv_ident
.Lv_tail:
    test        edx, edx
    jz          .Lv_done
    mov         eax, -1
    bzhi        eax, eax, edx
    kmovw       k5, eax
    lea         ecx, [rdx + rdx * 2]
    mov         rax, -1
    bzhi        rax, rax, rcx
    kmovq       k1, rax
    kshiftrq    k2, k1, 16
    kshiftrq    k3, k1, 32
    vbroadcastss zmm0, [rsi + 8]
    vmovaps     zmm1, zmm0
    vmovaps     zmm2, zmm0
    vmovups     zmm0{k1}, [rsi]
    vmovups     zmm1{k2}, [rsi + 64]
    vmovups     zmm2{k3}, [rsi + 128]
    vmovaps     [rsp], zmm0
    vmovaps     [rsp + 64], zmm1
    vmovaps     [rsp + 128], zmm2
    mov         rsi, rsp
    cmp         dword ptr [rdi + C_IDENT], 0
    jne         .Lv_tail_ident
    VERTEX_BODY 0
    jmp         .Lv_tail_store
.Lv_tail_ident:
    VERTEX_BODY 1
.Lv_tail_store:
    vmovdqu32   [r10]{k5}, zmm5
.Lv_done:
    vextractf32x8 ymm0, zmm28, 1
    vextractf32x8 ymm1, zmm29, 1
    vminps      ymm0, ymm0, ymm28
    vmaxps      ymm1, ymm1, ymm29
    vextractf128 xmm2, ymm0, 1
    vextractf128 xmm3, ymm1, 1
    vminps      xmm0, xmm0, xmm2
    vmaxps      xmm1, xmm1, xmm3
    vmovhlps    xmm2, xmm0, xmm0
    vmovhlps    xmm3, xmm1, xmm1
    vminps      xmm0, xmm0, xmm2
    vmaxps      xmm1, xmm1, xmm3
    vmovshdup   xmm2, xmm0
    vmovshdup   xmm3, xmm1
    vminss      xmm0, xmm0, xmm2
    vmaxss      xmm1, xmm1, xmm3
    vmovss      [rdi + C_ZMIN], xmm0
    vmovss      [rdi + C_ZMAX], xmm1
    vzeroupper
    leave
    ret
.size am_layer_codes, .-am_layer_codes

.set HQ,      1024
.set S_HHI,   (HQ + 32) * 4
.set S_HTAIL, S_HHI + (HQ + 32) * 4
.set S_HSIZE, S_HTAIL + 192

.globl am_slice_count
.hidden am_slice_count
.type am_slice_count, @function
.balign 64
am_slice_count:
    push        rbp
    mov         rbp, rsp
    push        rbx
    push        r12
    push        r13
    sub         rsp, S_HSIZE + 64
    and         rsp, -64
    mov         r8,  [rdi + C_IDX]
    mov         r9,  [rdi + C_NT]
    mov         r10, [rdi + C_CODE]
    mov         r11, [rdi + C_TRICODE]
    mov         rsi, [rdi + C_TRIMASK]
    mov         rdx, [rdi + C_HIST]
    lea         r13, [rsp + S_HHI]
    SPLIT3_CONSTANTS
    vpbroadcastd zmm30, [rip + one_d]
    vpbroadcastd zmm31, [rip + long_d]
    xor         eax, eax
    mov         r12d, r9d
    and         r12d, 15
    shr         r9, 4
    jz          .Lc_tail
    .balign 64
.Lc_group:
    vmovdqu32   zmm0, [r8]
    vmovdqu32   zmm1, [r8 + 64]
    vmovdqu32   zmm2, [r8 + 128]
    SPLIT3      zmm3, zmm4, zmm5, zmm0, zmm1, zmm2
    kxnorw      k1, k1, k1
    kxnorw      k2, k2, k2
    kxnorw      k3, k3, k3
    vpxord      zmm6, zmm6, zmm6
    vpxord      zmm7, zmm7, zmm7
    vpxord      zmm8, zmm8, zmm8
    vpgatherdd  zmm6{k1}, [r10 + zmm3 * 4]
    vpgatherdd  zmm7{k2}, [r10 + zmm4 * 4]
    vpgatherdd  zmm8{k3}, [r10 + zmm5 * 4]
    vpsrld      zmm9, zmm6, 1
    vpsrld      zmm10, zmm7, 1
    vpsrld      zmm11, zmm8, 1
    vpmaxsd     zmm12, zmm10, zmm11
    vpmaxsd     zmm13, zmm9, zmm11
    vpmaxsd     zmm14, zmm9, zmm10
    vpcmpgtd    k1, zmm9, zmm12
    vpcmpgtd    k2, zmm10, zmm13
    vpcmpgtd    k3, zmm11, zmm14
    vptestmd    k5, zmm6, zmm30
    vptestmd    k6, zmm7, zmm30
    vptestmd    k7, zmm8, zmm30
    kandw       k1, k1, k5
    kandw       k2, k2, k6
    kandw       k3, k3, k7
    vpsubd      zmm9{k1}, zmm9, zmm30
    vpsubd      zmm10{k2}, zmm10, zmm30
    vpsubd      zmm11{k3}, zmm11, zmm30
    vpminsd     zmm12, zmm9, zmm10
    vpmaxsd     zmm13, zmm9, zmm10
    vpminsd     zmm12, zmm12, zmm11
    vpmaxsd     zmm13, zmm13, zmm11
    kandnw      k1, k1, k5
    kandnw      k2, k2, k6
    kandnw      k3, k3, k7
    vpcmpgtd    k1{k1}, zmm9, zmm12
    vpcmpgtd    k2{k2}, zmm10, zmm12
    vpcmpgtd    k3{k3}, zmm11, zmm12
    korw        k1, k1, k2
    korw        k1, k1, k3
    vpsubd      zmm14, zmm13, zmm12
    vpcmpgtd    k5, zmm14, zmm31
    kandnw      k5, k1, k5
    vpcmpgtd    k4, zmm13, zmm12
    kandnw      k6, k5, k4
    vpmovdw     [r11], zmm9
    vpmovdw     [r11 + 32], zmm10
    vpmovdw     [r11 + 64], zmm11
    vpcompressd zmm12{k4}{z}, zmm12
    vpcompressd zmm13{k4}{z}, zmm13
    kmovw       [rsi], k6
    kmovw       [rsi + 2], k5
    kmovw       ecx, k4
    popcnt      ecx, ecx
    vmovdqu32   [rsp + rax * 4], zmm12
    vmovdqu32   [r13 + rax * 4], zmm13
    add         eax, ecx
    add         r8, 192
    add         r11, 96
    add         rsi, 4
    cmp         eax, HQ
    jae         .Lc_flush
.Lc_next:
    dec         r9
    jnz         .Lc_group
.Lc_tail:
    test        r12d, r12d
    jz          .Lc_last
    lea         rbx, [rsp + S_HTAIL]
    mov         r9, rax
    COPY_TAIL   r8, rbx, r12
    mov         rax, r9
    mov         r8, rbx
    xor         r12d, r12d
    mov         r9d, 1
    jmp         .Lc_group
.Lc_last:
    mov         r9d, 1
    test        eax, eax
    jz          .Lc_done
.Lc_flush:
    vpxord      zmm12, zmm12, zmm12
    vmovdqu32   [rsp + rax * 4], zmm12
    vmovdqu32   [r13 + rax * 4], zmm12
    xor         ecx, ecx
    .balign 32
.Lc_hist:
.irp n, 0, 1, 2, 3
    mov         ebx, [rsp + rcx * 4 + \n * 4]
    shl         ebx, 4
    add         dword ptr [rdx + rbx + \n * 4], 1
    mov         ebx, [r13 + rcx * 4 + \n * 4]
    shl         ebx, 4
    sub         dword ptr [rdx + rbx + \n * 4], 1
.endr
    add         ecx, 4
    cmp         ecx, eax
    jb          .Lc_hist
    xor         eax, eax
    jmp         .Lc_next
.Lc_done:
    lea         rsp, [rbp - 24]
    pop         r13
    pop         r12
    pop         rbx
    pop         rbp
    vzeroupper
    ret
.size am_slice_count, .-am_slice_count

.set QCAP,    320
.set QSTRIDE, QCAP * 4
.set Q_APEX,  0
.set Q_VA,    QSTRIDE
.set Q_VB,    QSTRIDE * 2
.set Q_EA,    QSTRIDE * 3
.set Q_EB,    QSTRIDE * 4
.set Q_P,     QSTRIDE * 5
.set S_TIDX,  QSTRIDE * 6
.set S_TEID,  S_TIDX + 192
.set S_TYPE,  S_TEID + 192
.set S_SPILL, S_TYPE + 64
.set S_SAVE,  S_SPILL + 11 * 64
.set S_LONG,  S_SAVE + 64
.set L_MIN,   0
.set L_MID,   128
.set L_MAX,   256
.set L_EL,    384
.set L_E1,    512
.set L_E2,    640
.set L_LO,    768
.set L_CM,    896
.set L_HI,    1024
.set L_ROT,   1152
.set L_PAR,   1280
.set P_L,     L_PAR
.set P_S1,    P_L + 768
.set P_S2,    P_S1 + 768
.set P_EE1,   P_S2 + 768
.set P_EE2,   P_EE1 + 128
.set S_ESIZE, S_LONG + P_EE2 + 128
.set QFULL,   256

.macro FETCH stream, x, y, z
    mov         eax,  [rsi + \stream]
    mov         ecx,  [rsi + \stream + 16]
    mov         edx,  [rsi + \stream + 32]
    mov         ebx,  [rsi + \stream + 48]
    vmovups     xmm0, [r8 + rax * 4]
    vinsertf32x4 zmm0, zmm0, [r8 + rcx * 4], 1
    vinsertf32x4 zmm0, zmm0, [r8 + rdx * 4], 2
    vinsertf32x4 zmm0, zmm0, [r8 + rbx * 4], 3
    mov         eax,  [rsi + \stream + 4]
    mov         ecx,  [rsi + \stream + 20]
    mov         edx,  [rsi + \stream + 36]
    mov         ebx,  [rsi + \stream + 52]
    vmovups     xmm1, [r8 + rax * 4]
    vinsertf32x4 zmm1, zmm1, [r8 + rcx * 4], 1
    vinsertf32x4 zmm1, zmm1, [r8 + rdx * 4], 2
    vinsertf32x4 zmm1, zmm1, [r8 + rbx * 4], 3
    mov         eax,  [rsi + \stream + 8]
    mov         ecx,  [rsi + \stream + 24]
    mov         edx,  [rsi + \stream + 40]
    mov         ebx,  [rsi + \stream + 56]
    vmovups     xmm2, [r8 + rax * 4]
    vinsertf32x4 zmm2, zmm2, [r8 + rcx * 4], 1
    vinsertf32x4 zmm2, zmm2, [r8 + rdx * 4], 2
    vinsertf32x4 zmm2, zmm2, [r8 + rbx * 4], 3
    mov         eax,  [rsi + \stream + 12]
    mov         ecx,  [rsi + \stream + 28]
    mov         edx,  [rsi + \stream + 44]
    mov         ebx,  [rsi + \stream + 60]
    vmovups     xmm3, [r8 + rax * 4]
    vinsertf32x4 zmm3, zmm3, [r8 + rcx * 4], 1
    vinsertf32x4 zmm3, zmm3, [r8 + rdx * 4], 2
    vinsertf32x4 zmm3, zmm3, [r8 + rbx * 4], 3
    vunpcklps   zmm4, zmm0, zmm1
    vunpckhps   zmm5, zmm0, zmm1
    vunpcklps   zmm6, zmm2, zmm3
    vunpckhps   zmm7, zmm2, zmm3
    vunpcklpd   \x, zmm4, zmm6
    vunpckhpd   \y, zmm4, zmm6
    vunpcklpd   \z, zmm5, zmm7
.endm

.macro EDGE k, vx, vy, vz, px, py
    vblendmpd   zmm12{\k}, zmm2, \vz
    vblendmpd   \px{\k}, zmm0, \vx
    vblendmpd   \py{\k}, zmm1, \vy
    vsubpd      zmm12, zmm9, zmm12
    vsubpd      \vz, zmm2, \vz
    vsubpd      \vx, zmm0, \vx
    vsubpd      \vy, zmm1, \vy
    vdivpd      zmm12, zmm12, \vz
    vmulpd      \vx, \vx, zmm12
    vmulpd      \vy, \vy, zmm12
    vaddpd      \px, \px, \vx
    vaddpd      \py, \py, \vy
    vaddpd      \px, \px, zmm31
    vaddpd      \py, \py, zmm31
    vcvtpd2qq   \px, \px, {rd-sae}
    vcvtpd2qq   \py, \py, {rd-sae}
.endm

.macro HALF_LOW
    vcvtps2pd   zmm0, ymm16
    vcvtps2pd   zmm1, ymm17
    vcvtps2pd   zmm2, ymm18
    vcvtps2pd   zmm3, ymm19
    vcvtps2pd   zmm4, ymm20
    vcvtps2pd   zmm5, ymm21
    vcvtps2pd   zmm6, ymm22
    vcvtps2pd   zmm7, ymm23
    vcvtps2pd   zmm8, ymm24
    vcvtps2pd   zmm9, ymm25
.endm

.macro HALF_HIGH
    vextractf32x8 ymm0, zmm16, 1
    vextractf32x8 ymm1, zmm17, 1
    vextractf32x8 ymm2, zmm18, 1
    vextractf32x8 ymm3, zmm19, 1
    vextractf32x8 ymm4, zmm20, 1
    vextractf32x8 ymm5, zmm21, 1
    vextractf32x8 ymm6, zmm22, 1
    vextractf32x8 ymm7, zmm23, 1
    vextractf32x8 ymm8, zmm24, 1
    vextractf32x8 ymm9, zmm25, 1
    vcvtps2pd   zmm0, ymm0
    vcvtps2pd   zmm1, ymm1
    vcvtps2pd   zmm2, ymm2
    vcvtps2pd   zmm3, ymm3
    vcvtps2pd   zmm4, ymm4
    vcvtps2pd   zmm5, ymm5
    vcvtps2pd   zmm6, ymm6
    vcvtps2pd   zmm7, ymm7
    vcvtps2pd   zmm8, ymm8
    vcvtps2pd   zmm9, ymm9
.endm

.macro ROWS ax, ay, bx, by, ie, io, base=rip, o0=row_0, o1=row_1, o2=row_2, o3=row_3
    vpunpcklqdq zmm0, \ax, \ay
    vpunpckhqdq zmm1, \ax, \ay
    vpunpcklqdq zmm2, \bx, \by
    vpunpckhqdq zmm3, \bx, \by
    vshufi64x2  zmm4, zmm0, zmm2, 0x44
    vshufi64x2  zmm6, zmm0, zmm2, 0xee
    vshufi64x2  zmm5, zmm1, zmm3, 0x44
    vshufi64x2  zmm7, zmm1, zmm3, 0xee
    vmovdqa64   zmm0, [\base + \o0]
    vmovdqa64   zmm1, zmm0
    vmovdqa64   zmm2, [\base + \o1]
    vmovdqa64   zmm3, zmm2
    vpermi2q    zmm0{k6}{z}, zmm4, \ie
    vpermi2q    zmm1{k6}{z}, zmm5, \io
    vpermi2q    zmm2{k6}{z}, zmm4, \ie
    vpermi2q    zmm3{k6}{z}, zmm5, \io
    vmovdqa64   zmm4, [\base + \o2]
    vmovdqa64   zmm5, zmm4
    vmovdqa64   zmm8, [\base + \o3]
    vmovdqa64   zmm9, zmm8
    vpermi2q    zmm4{k6}{z}, zmm6, \ie
    vpermi2q    zmm5{k6}{z}, zmm7, \io
    vpermi2q    zmm8{k6}{z}, zmm6, \ie
    vpermi2q    zmm9{k6}{z}, zmm7, \io
.endm

.macro PUT at, row
    mov         eax, [rsi + Q_P + \at * 4]
    mov         rdx, [r10 + rax * 8]
    vmovdqu64   [rdx]{k7}, \row
    prefetchw   [rdx + AHEAD]
    add         rdx, REC
    mov         [r10 + rax * 8], rdx
.endm

.macro PUT_TYPED at, row
    mov         eax, [rsi + Q_P + \at * 4]
    mov         rdx, [r10 + rax * 8]
    mov         ecx, [rdi + S_TYPE + \at * 4]
    vmovdqu64   [rdx]{k7}, \row
    mov         [rdx + 48], ecx
    add         rdx, REC
    mov         [r10 + rax * 8], rdx
.endm

.balign 64
.Lblock:
    FETCH       Q_APEX, zmm16, zmm17, zmm18
    FETCH       Q_VA, zmm19, zmm20, zmm21
    FETCH       Q_VB, zmm22, zmm23, zmm24
    vmovdqa32   zmm0, [rsi + Q_APEX]
    vmovdqa32   zmm26, [rsi + Q_P]
    mov         eax, [rsi + Q_P]
    xor         ecx, ecx
    sub         eax, 16
    cmovs       eax, ecx
    vpbroadcastd zmm1, eax
    vpsubd      zmm25, zmm26, zmm1
    vpcmpltud   k1, zmm25, dword ptr [rip + span_d]{1to16}
    kortestw    k1, k1
    jnc         .Lblock_gather
    vmovups     zmm2, [r9 + rax * 4]
    vpermi2ps   zmm25, zmm2, [r9 + rax * 4 + 64]
.Lblock_z:
    vpcmpltud   k1, zmm0, [rsi + Q_VA]
    vpcmpltud   k2, zmm0, [rsi + Q_VB]
    vcmpeqps    k3, zmm21, zmm25
    vcmpeqps    k4, zmm24, zmm25
    kortestw    k3, k4
    jz          .Lblock_math
    vmovaps     zmm28, zmm19
    vmovaps     zmm29, zmm20
    vmovaps     zmm30, zmm22
    vmovaps     zmm27, zmm23
.Lblock_math:
    HALF_LOW
    EDGE        k1, zmm3, zmm4, zmm5, zmm10, zmm11
    EDGE        k2, zmm6, zmm7, zmm8, zmm13, zmm14
    kshiftrw    k1, k1, 8
    kshiftrw    k2, k2, 8
    HALF_HIGH
    EDGE        k1, zmm3, zmm4, zmm5, zmm16, zmm17
    EDGE        k2, zmm6, zmm7, zmm8, zmm18, zmm19
    vmovdqa32   zmm0, [rsi + Q_EA]
    vmovdqa32   zmm1, [rsi + Q_EB]
    kortestw    k3, k4
    jnz         .Lblock_onplane
    vmovdqa32   zmm20, [rip + edges_02]
    vmovdqa32   zmm21, [rip + edges_13]
    vmovdqa32   zmm22, [rip + edges_8a]
    vmovdqa32   zmm23, [rip + edges_9b]
    vpermi2d    zmm20{k5}, zmm0, zmm1
    vpermi2d    zmm21{k5}, zmm0, zmm1
    vpermi2d    zmm22{k5}, zmm0, zmm1
    vpermi2d    zmm23{k5}, zmm0, zmm1
    cmp         r13d, 16
    jb          .Lblock_partial
    ROWS        zmm10, zmm11, zmm13, zmm14, zmm20, zmm21
    PUT         0, zmm0
    PUT         1, zmm1
    PUT         2, zmm2
    PUT         3, zmm3
    PUT         4, zmm4
    PUT         5, zmm5
    PUT         6, zmm8
    PUT         7, zmm9
    ROWS        zmm16, zmm17, zmm18, zmm19, zmm22, zmm23
    PUT         8, zmm0
    PUT         9, zmm1
    PUT         10, zmm2
    PUT         11, zmm3
    PUT         12, zmm4
    PUT         13, zmm5
    PUT         14, zmm8
    PUT         15, zmm9
    ret

.Lblock_gather:
    kxnorw      k1, k1, k1
    vxorps      xmm25, xmm25, xmm25
    vgatherdps  zmm25{k1}, [r9 + zmm26 * 4]
    jmp         .Lblock_z

.Lblock_onplane:
    kshiftrw    k1, k3, 8
    kshiftrw    k2, k4, 8
    vextractf32x8 ymm2, zmm28, 1
    vextractf32x8 ymm3, zmm29, 1
    vextractf32x8 ymm4, zmm30, 1
    vextractf32x8 ymm5, zmm27, 1
    vcvttps2qq  zmm10{k3}, ymm28
    vcvttps2qq  zmm11{k3}, ymm29
    vcvttps2qq  zmm13{k4}, ymm30
    vcvttps2qq  zmm14{k4}, ymm27
    vcvttps2qq  zmm16{k1}, ymm2
    vcvttps2qq  zmm17{k1}, ymm3
    vcvttps2qq  zmm18{k2}, ymm4
    vcvttps2qq  zmm19{k2}, ymm5
    vpternlogd  zmm6, zmm6, zmm6, 0xff
    vmovdqa32   zmm7, zmm6
    vpbroadcastd zmm8, [rip + third_d]
    vpmulld     zmm7{k3}, zmm8, [rsi + Q_VA]
    vmovdqa32   zmm9, zmm6
    vpmulld     zmm9{k4}, zmm8, [rsi + Q_VB]
    vmovdqa32   zmm0{k3}, zmm6
    vmovdqa32   zmm1{k4}, zmm6
    vmovdqa32   zmm20, [rip + edges_02]
    vmovdqa32   zmm21, [rip + edges_13]
    vmovdqa32   zmm22, [rip + edges_8a]
    vmovdqa32   zmm23, [rip + edges_9b]
    vpermi2d    zmm20{k5}, zmm0, zmm1
    vpermi2d    zmm21{k5}, zmm0, zmm1
    vpermi2d    zmm22{k5}, zmm0, zmm1
    vpermi2d    zmm23{k5}, zmm0, zmm1
    knotw       k1, k5
    vmovdqa32   zmm2, [rip + ids_02]
    vmovdqa32   zmm3, [rip + ids_13]
    vmovdqa32   zmm4, [rip + ids_8a]
    vmovdqa32   zmm5, [rip + ids_9b]
    vpermi2d    zmm2, zmm7, zmm9
    vpermi2d    zmm3, zmm7, zmm9
    vpermi2d    zmm4, zmm7, zmm9
    vpermi2d    zmm5, zmm7, zmm9
    vmovdqa32   zmm20{k1}, zmm2
    vmovdqa32   zmm21{k1}, zmm3
    vmovdqa32   zmm22{k1}, zmm4
    vmovdqa32   zmm23{k1}, zmm5
    kandw       k1, k3, k4
    vpbroadcastd zmm2{k1}{z}, [rip + one_d]
    vmovdqa32   [rdi + S_TYPE], zmm2
    cmp         r13d, 16
    jb          .Lblock_partial_typed
    ROWS        zmm10, zmm11, zmm13, zmm14, zmm20, zmm21
    PUT_TYPED   0, zmm0
    PUT_TYPED   1, zmm1
    PUT_TYPED   2, zmm2
    PUT_TYPED   3, zmm3
    PUT_TYPED   4, zmm4
    PUT_TYPED   5, zmm5
    PUT_TYPED   6, zmm8
    PUT_TYPED   7, zmm9
    ROWS        zmm16, zmm17, zmm18, zmm19, zmm22, zmm23
    PUT_TYPED   8, zmm0
    PUT_TYPED   9, zmm1
    PUT_TYPED   10, zmm2
    PUT_TYPED   11, zmm3
    PUT_TYPED   12, zmm4
    PUT_TYPED   13, zmm5
    PUT_TYPED   14, zmm8
    PUT_TYPED   15, zmm9
    ret

.Lblock_partial:
    vpxord      zmm2, zmm2, zmm2
    vmovdqa32   [rdi + S_TYPE], zmm2
.Lblock_partial_typed:
    ROWS        zmm10, zmm11, zmm13, zmm14, zmm20, zmm21
.irp n, 0, 1, 2, 3, 4, 5, 6, 7
    cmp         r13d, \n
    jbe         .Lblock_ret
  .if \n < 6
    PUT_TYPED   \n, zmm\n
  .elseif \n == 6
    PUT_TYPED   6, zmm8
  .else
    PUT_TYPED   7, zmm9
  .endif
.endr
    ROWS        zmm16, zmm17, zmm18, zmm19, zmm22, zmm23
.irp n, 8, 9, 10, 11, 12, 13, 14, 15
    cmp         r13d, \n
    jbe         .Lblock_ret
  .if \n == 8
    PUT_TYPED   8, zmm0
  .elseif \n == 9
    PUT_TYPED   9, zmm1
  .elseif \n == 10
    PUT_TYPED   10, zmm2
  .elseif \n == 11
    PUT_TYPED   11, zmm3
  .elseif \n == 12
    PUT_TYPED   12, zmm4
  .elseif \n == 13
    PUT_TYPED   13, zmm5
  .elseif \n == 14
    PUT_TYPED   14, zmm8
  .else
    PUT_TYPED   15, zmm9
  .endif
.endr
.Lblock_ret:
    ret

.macro ENQUEUE stream, src
    vpcompressd zmm15{k1}{z}, \src
    vmovdqu32   [rdi + \stream + r12 * 4], zmm15
.endm

.macro SETUP_EDGE at, ux, uy, uz, vx, vy, vz, k
    vblendmpd   zmm9{\k}, \ux, \vx
    vblendmpd   zmm10{\k}, \uy, \vy
    vblendmpd   zmm11{\k}, \uz, \vz
    vsubpd      zmm12, \ux, \vx
    vsubpd      zmm13, \uy, \vy
    vsubpd      zmm14, \uz, \vz
    vmovapd     [rsi + \at], zmm9
    vmovapd     [rsi + \at + 128], zmm10
    vmovapd     [rsi + \at + 256], zmm11
    vmovapd     [rsi + \at + 384], zmm12
    vmovapd     [rsi + \at + 512], zmm13
    vmovapd     [rsi + \at + 640], zmm14
.endm

.macro SETUP_HALF h
    SETUP_EDGE  (P_L + \h), zmm0, zmm1, zmm2, zmm6, zmm7, zmm8, k1
    SETUP_EDGE  (P_S1 + \h), zmm0, zmm1, zmm2, zmm3, zmm4, zmm5, k2
    SETUP_EDGE  (P_S2 + \h), zmm3, zmm4, zmm5, zmm6, zmm7, zmm8, k3
.endm

.macro PUT_RUN at, row
    mov         rdx, [r10 + rax * 8 + \at * 8]
    vmovdqu64   [rdx]{k7}, \row
    prefetchw   [rdx + AHEAD]
    add         rdx, REC
    mov         [r10 + rax * 8 + \at * 8], rdx
.endm

.balign 64
.Llong:
    FETCH       L_MIN, zmm16, zmm17, zmm18
    FETCH       L_MID, zmm19, zmm20, zmm21
    FETCH       L_MAX, zmm22, zmm23, zmm24
    vmovdqa32   zmm0, [rsi + L_MIN]
    vmovdqa32   zmm1, [rsi + L_MID]
    vpcmpltud   k1, zmm0, [rsi + L_MAX]
    vpcmpltud   k2, zmm0, [rsi + L_MID]
    vpcmpltud   k3, zmm1, [rsi + L_MAX]
    vmovaps     zmm25, zmm24
    HALF_LOW
    SETUP_HALF  0
    kshiftrw    k1, k1, 8
    kshiftrw    k2, k2, 8
    kshiftrw    k3, k3, 8
    HALF_HIGH
    SETUP_HALF  64
    vmovdqa32   zmm0, [rsi + L_EL]
    vmovdqa32   zmm1, [rsi + L_E1]
    vmovdqa32   zmm2, [rsi + L_E2]
    vmovdqa32   zmm3, [rsi + L_ROT]
    vptestmd    k1, zmm3, zmm3
    vpblendmd   zmm4{k1}, zmm0, zmm1
    vpblendmd   zmm5{k1}, zmm1, zmm0
    vpblendmd   zmm6{k1}, zmm0, zmm2
    vpblendmd   zmm7{k1}, zmm2, zmm0
    vmovdqa32   zmm8, [rip + zip_lo]
    vmovdqa32   zmm9, [rip + zip_hi]
    vmovdqa32   zmm10, zmm8
    vmovdqa32   zmm11, zmm9
    vpermi2d    zmm8, zmm4, zmm5
    vpermi2d    zmm9, zmm4, zmm5
    vpermi2d    zmm10, zmm6, zmm7
    vpermi2d    zmm11, zmm6, zmm7
    vmovdqa64   [rsi + P_EE1], zmm8
    vmovdqa64   [rsi + P_EE1 + 64], zmm9
    vmovdqa64   [rsi + P_EE2], zmm10
    vmovdqa64   [rsi + P_EE2 + 64], zmm11
    vbroadcastsd zmm25, [rip + half_pd]
    vpbroadcastd ymm26, [rip + eight_d]
    mov         eax, 0xaa
    kmovw       k4, eax
    xor         r12d, r12d
    .balign 32
.Llong_tri:
    mov         eax, [rsi + L_LO + r12 * 4]
    mov         ecx, [rsi + L_HI + r12 * 4]
    movsxd      rdx, dword ptr [rsi + L_ROT + r12 * 4]
    lea         rbx, [rip + rows_ab]
    add         rbx, rdx
    sub         ecx, eax
    vpbroadcastd ymm24, eax
    vpaddd      ymm24, ymm24, [rip + iota_d]
    vpbroadcastd ymm23, [rsi + L_CM + r12 * 4]
    vbroadcastsd zmm10, [rsi + P_L + r12 * 8]
    vbroadcastsd zmm11, [rsi + P_L + 128 + r12 * 8]
    vbroadcastsd zmm12, [rsi + P_L + 256 + r12 * 8]
    vbroadcastsd zmm13, [rsi + P_L + 384 + r12 * 8]
    vbroadcastsd zmm14, [rsi + P_L + 512 + r12 * 8]
    vbroadcastsd zmm15, [rsi + P_L + 640 + r12 * 8]
    vbroadcastsd zmm16, [rsi + P_S2 + r12 * 8]
    vbroadcastsd zmm17, [rsi + P_S2 + 128 + r12 * 8]
    vbroadcastsd zmm18, [rsi + P_S2 + 256 + r12 * 8]
    vbroadcastsd zmm19, [rsi + P_S2 + 384 + r12 * 8]
    vbroadcastsd zmm20, [rsi + P_S2 + 512 + r12 * 8]
    vbroadcastsd zmm21, [rsi + P_S2 + 640 + r12 * 8]
    vpbroadcastq zmm22, [rsi + P_EE2 + r12 * 8]
    .balign 32
.Llong_step:
    vpcmpgtd    k1, ymm23, ymm24
    vcvtps2pd   zmm0, [r9 + rax * 4]
    vsubpd      zmm1, zmm0, zmm12
    vblendmpd   zmm2{k1}, zmm18, qword ptr [rsi + P_S1 + 256 + r12 * 8]{1to8}
    vblendmpd   zmm3{k1}, zmm21, qword ptr [rsi + P_S1 + 640 + r12 * 8]{1to8}
    vdivpd      zmm1, zmm1, zmm15
    vsubpd      zmm2, zmm0, zmm2
    vblendmpd   zmm6{k1}, zmm19, qword ptr [rsi + P_S1 + 384 + r12 * 8]{1to8}
    vblendmpd   zmm7{k1}, zmm20, qword ptr [rsi + P_S1 + 512 + r12 * 8]{1to8}
    vdivpd      zmm2, zmm2, zmm3
    vblendmpd   zmm8{k1}, zmm16, qword ptr [rsi + P_S1 + r12 * 8]{1to8}
    vblendmpd   zmm9{k1}, zmm17, qword ptr [rsi + P_S1 + 128 + r12 * 8]{1to8}
    vmulpd      zmm4, zmm13, zmm1
    vmulpd      zmm5, zmm14, zmm1
    vmulpd      zmm6, zmm6, zmm2
    vmulpd      zmm7, zmm7, zmm2
    vaddpd      zmm4, zmm10, zmm4
    vaddpd      zmm5, zmm11, zmm5
    vaddpd      zmm8, zmm8, zmm6
    vaddpd      zmm9, zmm9, zmm7
    vaddpd      zmm4, zmm4, zmm25
    vaddpd      zmm5, zmm5, zmm25
    vaddpd      zmm8, zmm8, zmm25
    vaddpd      zmm9, zmm9, zmm25
    vpblendmq   zmm6{k1}, zmm22, qword ptr [rsi + P_EE1 + r12 * 8]{1to8}
    vcvtpd2qq   zmm4, zmm4, {rd-sae}
    vcvtpd2qq   zmm5, zmm5, {rd-sae}
    vcvtpd2qq   zmm8, zmm8, {rd-sae}
    vcvtpd2qq   zmm9, zmm9, {rd-sae}
    vpternlogd  zmm27, zmm27, zmm27, 0xff
    vpternlogd  zmm28, zmm28, zmm28, 0xff
    vpunpcklqdq zmm27{k4}, zmm6, zmm6
    vpunpckhqdq zmm28{k4}, zmm6, zmm6
    ROWS        zmm4, zmm5, zmm8, zmm9, zmm27, zmm28, rbx, 0, 64, 128, 192
    cmp         ecx, 8
    jb          .Llong_partial
    PUT_RUN     0, zmm0
    PUT_RUN     1, zmm1
    PUT_RUN     2, zmm2
    PUT_RUN     3, zmm3
    PUT_RUN     4, zmm4
    PUT_RUN     5, zmm5
    PUT_RUN     6, zmm8
    PUT_RUN     7, zmm9
    add         eax, 8
    vpaddd      ymm24, ymm24, ymm26
    sub         ecx, 8
    jnz         .Llong_step
.Llong_next:
    inc         r12d
    cmp         r12d, r13d
    jb          .Llong_tri
    ret
.Llong_partial:
    PUT_RUN     0, zmm0
    cmp         ecx, 1
    jbe         .Llong_next
    PUT_RUN     1, zmm1
    cmp         ecx, 2
    jbe         .Llong_next
    PUT_RUN     2, zmm2
    cmp         ecx, 3
    jbe         .Llong_next
    PUT_RUN     3, zmm3
    cmp         ecx, 4
    jbe         .Llong_next
    PUT_RUN     4, zmm4
    cmp         ecx, 5
    jbe         .Llong_next
    PUT_RUN     5, zmm5
    cmp         ecx, 6
    jbe         .Llong_next
    PUT_RUN     6, zmm8
    jmp         .Llong_next

.macro SORT_STEP ca, cb, ia, ib, oa, ob, k
    vpcmpgtd    \k, \ca, \cb
    vpminsd     zmm15, \ca, \cb
    vpmaxsd     \cb, \ca, \cb
    vmovdqa32   \ca, zmm15
    vpblendmd   zmm15{\k}, \ia, \ib
    vmovdqa32   \ib{\k}, \ia
    vmovdqa32   \ia, zmm15
    vpblendmd   zmm15{\k}, \oa, \ob
    vmovdqa32   \ob{\k}, \oa
    vmovdqa32   \oa, zmm15
.endm

.macro ENQUEUE_LONG stream, src
    vpcompressd zmm15{k1}{z}, \src
    vmovdqu32   [rdi + S_LONG + \stream + rsi * 4], zmm15
.endm

.macro EMIT_CONSTANTS
    SPLIT3_CONSTANTS
    vpbroadcastd zmm30, [rip + one_d]
    vbroadcastsd zmm31, [rip + half_pd]
.endm

.globl am_slice_emit
.hidden am_slice_emit
.type am_slice_emit, @function
.balign 64
am_slice_emit:
    push        rbp
    mov         rbp, rsp
    push        rbx
    push        r12
    push        r13
    push        r14
    push        r15
    sub         rsp, S_ESIZE + 64
    and         rsp, -64
    mov         r8,  [rdi + C_VERTS]
    mov         r9,  [rdi + C_ZS]
    mov         r10, [rdi + C_CURSOR]
    mov         r11, [rdi + C_IDX]
    mov         r15, [rdi + C_EID]
    mov         rbx, [rdi + C_TRICODE]
    mov         r14, [rdi + C_TRIMASK]
    mov         rcx, [rdi + C_NT]
    mov         rdi, rsp
    vpxord      zmm0, zmm0, zmm0
    xor         eax, eax
.Le_clear:
    vmovdqa32   [rdi + rax], zmm0
    add         eax, 64
    cmp         eax, S_ESIZE
    jb          .Le_clear
    mov         eax, 0xcccc
    kmovw       k5, eax
    mov         eax, 0x3f
    kmovw       k6, eax
    mov         eax, 0x7f
    kmovw       k7, eax
    EMIT_CONSTANTS
    xor         r12d, r12d
    mov         edx, ecx
    and         edx, 15
    mov         [rdi + S_SAVE], edx
    mov         dword ptr [rdi + S_SAVE + 32], 0
    shr         rcx, 4
    jz          .Le_tail
    .balign 64
.Le_group:
    mov         eax, [r14]
    test        eax, eax
    jz          .Le_skip
    vmovdqu32   zmm12, [r11]
    vmovdqu32   zmm13, [r11 + 64]
    vmovdqu32   zmm14, [r11 + 128]
    SPLIT3      zmm0, zmm1, zmm2, zmm12, zmm13, zmm14
    vmovdqu32   zmm12, [r15]
    vmovdqu32   zmm13, [r15 + 64]
    vmovdqu32   zmm14, [r15 + 128]
    SPLIT3      zmm3, zmm4, zmm5, zmm12, zmm13, zmm14
    vpaddd      zmm12, zmm0, zmm0
    vpaddd      zmm13, zmm1, zmm1
    vpaddd      zmm14, zmm2, zmm2
    vpaddd      zmm0, zmm0, zmm12
    vpaddd      zmm1, zmm1, zmm13
    vpaddd      zmm2, zmm2, zmm14
    vpmovzxwd   zmm6, [rbx]
    vpmovzxwd   zmm7, [rbx + 32]
    vpmovzxwd   zmm8, [rbx + 64]
    mov         edx, eax
    shr         edx, 16
    jnz         .Le_long
.Le_short:
    movzx       eax, ax
    test        eax, eax
    jz          .Le_next
    vpminsd     zmm9, zmm6, zmm7
    vpmaxsd     zmm10, zmm6, zmm7
    vpminsd     zmm9, zmm9, zmm8
    vpmaxsd     zmm10, zmm10, zmm8
    kmovw       k1, eax
    .balign 32
.Le_round:
    vpcmpgtd    k2, zmm6, zmm9
    vpcmpgtd    k3, zmm7, zmm9
    vpcmpgtd    k4, zmm8, zmm9
    kxnorw      k0, k2, k3
    kxorw       k3, k2, k3
    kxnorw      k2, k2, k4
    kxorw       k4, k3, k4
    vmovdqa32   zmm11, zmm0
    vmovdqa32   zmm12, zmm1
    vmovdqa32   zmm13, zmm2
    vmovdqa32   zmm11{k2}, zmm1
    vmovdqa32   zmm12{k2}, zmm2
    vmovdqa32   zmm13{k2}, zmm0
    kmovw       k3, k0
    vmovdqa32   zmm11{k3}, zmm2
    vmovdqa32   zmm12{k3}, zmm0
    vmovdqa32   zmm13{k3}, zmm1
    vpblendmd   zmm14{k4}, zmm13, zmm12
    vpblendmd   zmm12{k4}, zmm12, zmm13
    ENQUEUE     Q_APEX, zmm11
    ENQUEUE     Q_VA, zmm14
    ENQUEUE     Q_VB, zmm12
    vmovdqa32   zmm12, zmm3
    vmovdqa32   zmm13, zmm5
    vmovdqa32   zmm12{k2}, zmm4
    vmovdqa32   zmm13{k2}, zmm3
    vmovdqa32   zmm12{k3}, zmm5
    vmovdqa32   zmm13{k3}, zmm4
    vpblendmd   zmm14{k4}, zmm13, zmm12
    vpblendmd   zmm12{k4}, zmm12, zmm13
    ENQUEUE     Q_EA, zmm14
    ENQUEUE     Q_EB, zmm12
    ENQUEUE     Q_P, zmm9
    popcnt      eax, eax
    add         r12d, eax
    vpaddd      zmm9, zmm9, zmm30
    cmp         r12d, QFULL
    jae         .Le_flush
.Le_round_next:
    vpcmpgtd    k1{k1}, zmm10, zmm9
    kmovw       eax, k1
    test        eax, eax
    jnz         .Le_round
.Le_next:
    cmp         dword ptr [rdi + S_SAVE + 32], 16
    jae         .Le_long_flush
.Le_skip:
    add         r11, 192
    add         r15, 192
    add         rbx, 96
    add         r14, 4
    dec         rcx
    jnz         .Le_group
.Le_tail:
    mov         r13d, [rdi + S_SAVE]
    test        r13d, r13d
    jz          .Le_finish
    mov         dword ptr [rdi + S_SAVE], 0
    lea         rsi, [rdi + S_TIDX]
    COPY_TAIL   r11, rsi, r13
    mov         r11, rsi
    lea         rsi, [rdi + S_TEID]
    COPY_TAIL   r15, rsi, r13
    mov         r15, rsi
    mov         ecx, 1
    jmp         .Le_group

.Le_flush:
    mov         [rdi + S_SAVE + 8], rcx
    mov         [rdi + S_SAVE + 16], rbx
    kmovw       [rdi + S_SAVE + 24], k1
.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
    vmovdqa32   [rdi + S_SPILL + \n * 64], zmm\n
.endr
    mov         rsi, rdi
    mov         r13d, r12d
.Le_flush_block:
    call        .Lblock
    add         rsi, 64
    sub         r13d, 16
    cmp         r13d, 16
    jae         .Le_flush_block
    mov         r12d, r13d
.irp n, Q_APEX, Q_VA, Q_VB, Q_EA, Q_EB, Q_P
    vmovdqa32   zmm0, [rsi + \n]
    vmovdqa32   [rdi + \n], zmm0
.endr
.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
    vmovdqa32   zmm\n, [rdi + S_SPILL + \n * 64]
.endr
    kmovw       k1, [rdi + S_SAVE + 24]
    mov         rbx, [rdi + S_SAVE + 16]
    mov         rcx, [rdi + S_SAVE + 8]
    EMIT_CONSTANTS
    jmp         .Le_round_next

.Le_long:
    kmovw       k1, edx
    vmovdqa32   zmm9, zmm6
    vmovdqa32   zmm10, zmm7
    vmovdqa32   zmm11, zmm8
    vmovdqa32   zmm12, zmm0
    vmovdqa32   zmm13, zmm1
    vmovdqa32   zmm14, zmm2
    vmovdqa32   zmm22, zmm4
    vmovdqa32   zmm23, zmm5
    vmovdqa32   zmm24, zmm3
    SORT_STEP   zmm9, zmm10, zmm12, zmm13, zmm22, zmm23, k2
    SORT_STEP   zmm10, zmm11, zmm13, zmm14, zmm23, zmm24, k3
    SORT_STEP   zmm9, zmm10, zmm12, zmm13, zmm22, zmm23, k4
    kxorw       k2, k2, k3
    kxorw       k2, k2, k4
    vpbroadcastd zmm25{k2}{z}, [rip + swap_d]
    mov         esi, [rdi + S_SAVE + 32]
    ENQUEUE_LONG L_MIN, zmm12
    ENQUEUE_LONG L_MID, zmm13
    ENQUEUE_LONG L_MAX, zmm14
    ENQUEUE_LONG L_EL, zmm23
    ENQUEUE_LONG L_E1, zmm24
    ENQUEUE_LONG L_E2, zmm22
    ENQUEUE_LONG L_LO, zmm9
    ENQUEUE_LONG L_CM, zmm10
    ENQUEUE_LONG L_HI, zmm11
    ENQUEUE_LONG L_ROT, zmm25
    popcnt      edx, edx
    add         esi, edx
    mov         [rdi + S_SAVE + 32], esi
    jmp         .Le_short

.Le_long_flush:
    mov         [rdi + S_SAVE + 8], rcx
    mov         [rdi + S_SAVE + 16], rbx
    mov         [rdi + S_SAVE + 40], r12
    lea         rsi, [rdi + S_LONG]
    mov         r13d, 16
    call        .Llong
.irp n, L_MIN, L_MID, L_MAX, L_EL, L_E1, L_E2, L_LO, L_CM, L_HI, L_ROT
    vmovdqa32   zmm0, [rsi + \n + 64]
    vmovdqa32   [rsi + \n], zmm0
.endr
    mov         r12, [rdi + S_SAVE + 40]
    mov         rbx, [rdi + S_SAVE + 16]
    mov         rcx, [rdi + S_SAVE + 8]
    sub         dword ptr [rdi + S_SAVE + 32], 16
    EMIT_CONSTANTS
    jmp         .Le_skip

.Le_finish:
    mov         r13d, [rdi + S_SAVE + 32]
    test        r13d, r13d
    jz          .Le_finish_short
    mov         [rdi + S_SAVE + 40], r12
    lea         rsi, [rdi + S_LONG]
    call        .Llong
    mov         r12, [rdi + S_SAVE + 40]
    vbroadcastsd zmm31, [rip + half_pd]
.Le_finish_short:
    mov         rsi, rdi
    mov         r13d, r12d
.Le_finish_block:
    test        r13d, r13d
    jle         .Le_done
    call        .Lblock
    add         rsi, 64
    sub         r13d, 16
    jmp         .Le_finish_block
.Le_done:
    lea         rsp, [rbp - 40]
    pop         r15
    pop         r14
    pop         r13
    pop         r12
    pop         rbx
    pop         rbp
    vzeroupper
    ret
.size am_slice_emit, .-am_slice_emit

.section .rodata
.balign 64
prev_corner: .long 2,0,1,0,2,0,1,0,2,0,1,0,2,0,1,0
iota_16:  .long 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
join_xy0: .long 0,16,0,1,17,0,2,18,0,3,19,0,4,20,0,5
join_z0:  .long 0,1,16,3,4,17,6,7,18,9,10,19,12,13,20,15
join_xy1: .long 21,0,6,22,0,7,23,0,8,24,0,9,25,0,10,26
join_z1:  .long 0,21,2,3,22,5,6,23,8,9,24,11,12,25,14,15
join_xy2: .long 0,11,27,0,12,28,0,13,29,0,14,30,0,15,31,0
join_z2:  .long 26,1,2,27,4,5,28,7,8,29,10,11,30,13,14,31
three_d:  .long 3
long_16:  .long 16
max_d:    .long 0x7fffffff
half_ps:  .float 0.5
three_ps: .float 3.0
abs_pd:   .quad 0x7fffffffffffffff
one_pd:   .double 1.0
tiny_pd:  .double 0.000000000001

.text

.macro BEGIN name
.globl \name
.hidden \name
.type \name, @function
.balign 64
\name:
.endm

.macro FINISH name
.size \name, .-\name
.endm

.macro JOIN3 d0, d1, d2, a, b, c
    vmovdqa32   \d0, [rip + join_xy0]
    vmovdqa32   \d1, [rip + join_xy1]
    vmovdqa32   \d2, [rip + join_xy2]
    vpermi2d    \d0, \a, \b
    vpermi2d    \d1, \a, \b
    vpermi2d    \d2, \a, \b
    vmovdqa32   zmm15, [rip + join_z0]
    vpermt2d    \d0, zmm15, \c
    vmovdqa32   zmm15, [rip + join_z1]
    vpermt2d    \d1, zmm15, \c
    vmovdqa32   zmm15, [rip + join_z2]
    vpermt2d    \d2, zmm15, \c
.endm

.macro SAVE_REGS
    push        rbx
    push        rbp
    push        r12
    push        r13
    push        r14
    push        r15
.endm

.macro RESTORE_REGS
    pop         r15
    pop         r14
    pop         r13
    pop         r12
    pop         rbp
    pop         rbx
.endm

.set LOCAL_SLOTS, 8192
.set STL_RECORD,  50

.macro WELD_CORNER j, crc, key, id, id16
    mov         eax, \crc
    and         eax, LOCAL_SLOTS - 1
.Lw_probe\j:
    movzx       \id, word ptr [r8 + rax * 2]
    cmp         \id, 0xffff
    je          .Lw_new\j
    mov         r14d, \id
    shl         r14d, 4
    vaddps      xmm5{k7}{z}, xmm31, [rcx + r14]
    vpxor       xmm5, xmm5, \key
    vptest      xmm5, xmm5
    jnz         .Lw_next\j
.Lw_found\j:
    mov         [rdx + 2 * \j], \id16
.endm

.macro WELD_CORNER_COLD j, crc, id, id16
.Lw_next\j:
    inc         eax
    and         eax, LOCAL_SLOTS - 1
    jmp         .Lw_probe\j
.Lw_new\j:
    mov         \id, r9d
    mov         [r8 + rax * 2], \id16
    vmovups     xmm5, [rdi + 12 * \j]
    vpinsrd     xmm5, xmm5, \crc, 3
    vmovups     [r10], xmm5
    add         r10, 16
    inc         r9d
    jmp         .Lw_found\j
.endm

BEGIN am_weld_block
    SAVE_REGS
    mov         rax, rsp
    sub         rsp, 128
    and         rsp, -64
    mov         [rsp + 64], rax
    vpternlogd  zmm0, zmm0, zmm0, 0xff
    xor         eax, eax
.Lw_clear:
    vmovdqu64   [r8 + rax], zmm0
    vmovdqu64   [r8 + rax + 64], zmm0
    add         eax, 128
    cmp         eax, LOCAL_SLOTS * 2
    jb          .Lw_clear
    vpxord      zmm31, zmm31, zmm31
    mov         eax, 7
    kmovw       k7, eax
    mov         eax, 0x1ff
    kmovw       k5, eax
    kxorw       k6, k6, k6
    xor         r9d, r9d
    mov         r10, rcx
    .balign 64
.Lw_record:
    vmovups     zmm0, [rdi]
    prefetcht0  [rdi + 1024]
    vfpclassps  k1{k5}, zmm0, 0x99
    vaddps      zmm0{k5}{z}, zmm0, zmm31
    korw        k6, k6, k1
    vmovaps     [rsp], zmm0
    mov         r11d, -1
    mov         r12d, -1
    mov         r13d, -1
    crc32       r11, qword ptr [rsp]
    crc32       r12, qword ptr [rsp + 12]
    crc32       r13, qword ptr [rsp + 24]
    crc32       r11d, dword ptr [rsp + 8]
    crc32       r12d, dword ptr [rsp + 20]
    crc32       r13d, dword ptr [rsp + 32]
    vmovaps     xmm1{k7}{z}, xmm0
    valignd     zmm2{k7}{z}, zmm0, zmm0, 3
    valignd     zmm3{k7}{z}, zmm0, zmm0, 6
    WELD_CORNER 0, r11d, xmm1, r15d, r15w
    WELD_CORNER 1, r12d, xmm2, ebp, bp
    WELD_CORNER 2, r13d, xmm3, ebx, bx
    cmp         r15d, ebp
    je          .Lw_bad
    cmp         r15d, ebx
    je          .Lw_bad
    cmp         ebp, ebx
    je          .Lw_bad
    add         rdi, STL_RECORD
    add         rdx, 6
    dec         rsi
    jnz         .Lw_record
    kortestw    k6, k6
    jnz         .Lw_bad
    mov         eax, r9d
.Lw_done:
    mov         rsp, [rsp + 64]
    RESTORE_REGS
    vzeroupper
    ret
.Lw_bad:
    mov         rax, -1
    jmp         .Lw_done
    WELD_CORNER_COLD 0, r11d, r15d, r15w
    WELD_CORNER_COLD 1, r12d, ebp, bp
    WELD_CORNER_COLD 2, r13d, ebx, bx
FINISH am_weld_block

.set G_SLOTS,  0
.set G_MASK,   8
.set G_OWNERS, 16
.set WELD_AHEAD, 12

BEGIN am_weld_shard
    push        rbx
    push        rbp
    mov         r9,  [r8 + G_MASK]
    mov         r10, [r8 + G_OWNERS]
    mov         r8,  [r8 + G_SLOTS]
    lea         r10, [r10 + rcx * 4]
    inc         ecx
    vpxor       xmm3, xmm3, xmm3
    mov         eax, 7
    kmovw       k7, eax
    test        rdx, rdx
    jz          .Lm_done
    .balign 64
.Lm_vertex:
    mov         eax, [rdi + 12 + WELD_AHEAD * 16]
    and         rax, r9
    shl         rax, 4
    prefetchw   [r8 + rax]
    movzx       r11d, word ptr [rsi]
    vaddps      xmm0{k7}{z}, xmm3, [rdi]
    mov         eax, [rdi + 12]
    and         rax, r9
    shl         rax, 4
.Lm_probe:
    vmovdqu     xmm1, [r8 + rax]
    vpcmpeqd    k1, xmm0, xmm1
    kmovw       ebx, k1
    mov         ebp, [r8 + rax + 12]
    test        ebp, ebp
    jz          .Lm_new
    and         ebx, 7
    cmp         ebx, 7
    jne         .Lm_next
    dec         ebp
    mov         [r10 + r11 * 4], ebp
    add         rsi, 2
    add         rdi, 16
    dec         rdx
    jnz         .Lm_vertex
    jmp         .Lm_done
.Lm_next:
    shr         rax, 4
    inc         rax
    and         rax, r9
    shl         rax, 4
    jmp         .Lm_probe
.Lm_new:
    lea         ebx, [rcx + r11]
    vpinsrd     xmm0, xmm0, ebx, 3
    vmovdqu     [r8 + rax], xmm0
    dec         ebx
    mov         [r10 + r11 * 4], ebx
    add         rsi, 2
    add         rdi, 16
    dec         rdx
    jnz         .Lm_vertex
.Lm_done:
    pop         rbp
    pop         rbx
    vzeroupper
    ret
FINISH am_weld_shard

BEGIN am_weld_apply
    mov         eax, esi
    and         eax, 15
    shr         rsi, 4
    jz          .La_tail
    .balign 32
.La_loop:
    vpmovzxwd   zmm1, [rdi]
    kxnorw      k1, k1, k1
    vpxord      zmm0, zmm0, zmm0
    vpgatherdd  zmm0{k1}, [rdx + zmm1 * 4]
    vmovdqu32   [rcx], zmm0
    add         rdi, 32
    add         rcx, 64
    dec         rsi
    jnz         .La_loop
.La_tail:
    test        eax, eax
    jz          .La_done
    mov         r8d, -1
    bzhi        r8d, r8d, eax
    kmovw       k1, r8d
    kmovw       k2, r8d
    vpmovzxwd   zmm1{k2}{z}, [rdi]
    vpxord      zmm0, zmm0, zmm0
    vpgatherdd  zmm0{k1}, [rdx + zmm1 * 4]
    vmovdqu32   [rcx]{k2}, zmm0
.La_done:
    vzeroupper
    ret
FINISH am_weld_apply

BEGIN am_bounds
    vmovups     zmm0, [rdi]
    vmovups     zmm1, [rdi + 64]
    vmovups     zmm2, [rdi + 128]
    vmovaps     zmm3, zmm0
    vmovaps     zmm4, zmm1
    vmovaps     zmm5, zmm2
    jmp         .Lb_next
    .balign 32
.Lb_loop:
    vminps      zmm0, zmm0, [rdi]
    vminps      zmm1, zmm1, [rdi + 64]
    vminps      zmm2, zmm2, [rdi + 128]
    vmaxps      zmm3, zmm3, [rdi]
    vmaxps      zmm4, zmm4, [rdi + 64]
    vmaxps      zmm5, zmm5, [rdi + 128]
.Lb_next:
    add         rdi, 192
    dec         rsi
    jnz         .Lb_loop
    vmovups     [rdx], zmm0
    vmovups     [rdx + 64], zmm1
    vmovups     [rdx + 128], zmm2
    vmovups     [rdx + 192], zmm3
    vmovups     [rdx + 256], zmm4
    vmovups     [rdx + 320], zmm5
    vzeroupper
    ret
FINISH am_bounds

BEGIN am_corner_histogram
    test        rsi, rsi
    jz          2f
    .balign 32
1:
.irp n, 0, 4, 8
    mov         eax, [rdi + \n]
    shrx        eax, eax, ecx
    inc         dword ptr [rdx + rax * 4]
.endr
    add         rdi, 12
    dec         rsi
    jnz         1b
2:
    ret
FINISH am_corner_histogram

BEGIN am_corner_scatter
    mov         eax, 7
    kmovw       k7, eax
    lea         rax, [rsi + rsi * 2]
    lea         rdi, [rdi + rax * 4]
    lea         eax, [rsi * 4]
    vmovd       xmm4, eax
    vpslldq     xmm4, xmm4, 4
    vmovd       xmm5, dword ptr [rip + one_d]
    vpslldq     xmm5, xmm5, 4
    sub         rdx, rsi
    jz          2f
    .balign 32
1:
    vmovdqu32   xmm0{k7}{z}, [rdi]
    prefetcht0  [rdi + 512]
    vpshufd     xmm1, xmm0, 0x9c
    vpshufd     xmm2, xmm0, 0x2d
    vpshufd     xmm3, xmm0, 0x4e
    vpor        xmm1, xmm1, xmm4
    vpaddd      xmm4, xmm4, xmm5
    vpor        xmm2, xmm2, xmm4
    vpaddd      xmm4, xmm4, xmm5
    vpor        xmm3, xmm3, xmm4
    vpaddd      xmm4, xmm4, xmm5
    vpaddd      xmm4, xmm4, xmm5
.irp n, 1, 2, 3
    mov         eax, [rdi + (\n - 1) * 4]
    shrx        eax, eax, r9d
    mov         r10d, [rcx + rax * 4]
    lea         r11d, [r10 + 1]
    mov         [rcx + rax * 4], r11d
    shl         r10, 4
    vmovdqu     [r8 + r10], xmm\n
.endr
    add         rdi, 12
    dec         rdx
    jnz         1b
2:
    ret
FINISH am_corner_scatter

BEGIN am_ring_build
    push        rbx
    lea         r10, [r8 + 2]
    xor         eax, eax
    vpxord      zmm0, zmm0, zmm0
1:
    vmovdqu32   [rcx + rax * 4], zmm0
    add         rax, 16
    cmp         rax, r10
    jb          1b
    mov         rax, rdx
    neg         rax
    lea         r11, [rcx + rax * 4 + 4]
    mov         r10, rdi
    mov         rbx, rsi
    test        rsi, rsi
    jz          3f
    .balign 32
2:
    mov         eax, [r10]
    inc         dword ptr [r11 + rax * 4]
    add         r10, 16
    dec         rbx
    jnz         2b
3:
    lea         r10, [rcx + 4]
    xor         eax, eax
    xor         ebx, ebx
    .balign 32
4:
    mov         edx, [r10]
    mov         [r10], eax
    add         eax, edx
    cmp         edx, ebx
    cmova       ebx, edx
    add         r10, 4
    dec         r8
    jnz         4b
    test        rsi, rsi
    jz          6f
    .balign 32
5:
    mov         eax, [rdi]
    mov         edx, [r11 + rax * 4]
    lea         r10d, [rdx + 1]
    mov         [r11 + rax * 4], r10d
    lea         rdx, [rdx + rdx * 2]
    mov         rax, [rdi + 4]
    mov         r10d, [rdi + 12]
    mov         [r9 + rdx * 4], rax
    mov         [r9 + rdx * 4 + 8], r10d
    add         rdi, 16
    dec         rsi
    jnz         5b
6:
    mov         eax, ebx
    pop         rbx
    vzeroupper
    ret
FINISH am_ring_build

.set X_IDX,     0
.set X_START,   8
.set X_RING,    16
.set X_NBR,     24
.set X_SCRATCH, 32
.set X_STRIDE,  40
.set X_EID,     48
.set X_COP,     56
.set X_VERTS,   64
.set X_TOL,     72
.set X_MAT,     80

.set RING_OPEN,  1
.set RING_MULTI, 2
.set RING_BAIL,  4

.set F_N,    0
.set F_P,    64
.set F_F,    128
.set F_J,    192
.set F_C,    256
.set F_CP,   320
.set F_M,    384
.set F_PERM, 448
.set Q_V,    512
.set Q_W,    640
.set Q_O1,   768
.set Q_O2,   896
.set Q_J1,   1024
.set Q_J2,   1152
.set Q_ID,   1280
.set F_XYZ,  1408
.set F_SAVE, F_XYZ + 12 * 64
.set F_SIZE, F_SAVE + 128

.macro RING_CONSTANTS
    SPLIT3_CONSTANTS
    vpbroadcastd zmm22, [rip + three_d]
    vmovdqa32   zmm23, [rip + prev_corner]
.endm

.macro RING_LOAD at, count, bail
    mov         ebx, -1
    bzhi        ebx, ebx, \count
    kmovw       k7, ebx
    vmovdqu32   zmm12, [\at]
    vmovdqu32   zmm13, [\at + 64]
    vmovdqu32   zmm14, [\at + 128]
    SPLIT3      zmm0, zmm6, zmm7, zmm12, zmm13, zmm14
    vpsrld      zmm1, zmm0, 2
    vpandd      zmm2, zmm0, zmm22
    vpaddd      zmm3, zmm1, zmm1
    vpaddd      zmm3, zmm3, zmm1
    vpermd      zmm5, zmm2, zmm23
    vpaddd      zmm5, zmm5, zmm3
    vpaddd      zmm9, zmm3, zmm2
    vpbroadcastd zmm8, r12d
    vpcmpeqd    k1{k7}, zmm6, zmm8
    vpcmpeqd    k2{k7}, zmm7, zmm8
    kortestw    k1, k2
    jnz         \bail
.endm

.macro WIDE_LOAD bail
    mov         rbp, [rdi + X_SCRATCH]
    mov         rdx, [rdi + X_STRIDE]
    lea         rax, [rax + rax * 2]
    lea         r13, [r9 + rax * 4]
    xor         esi, esi
9:
    mov         eax, ecx
    sub         eax, esi
    cmp         eax, 16
    jb          8f
    mov         eax, 16
8:
    RING_LOAD   r13, eax, \bail
    add         r13, 192
    knotw       k1, k7
    vpternlogd  zmm6{k1}, zmm6, zmm6, 0xff
    vpternlogd  zmm7{k1}, zmm7, zmm7, 0xff
    lea         rbx, [rbp + rsi * 4]
    vmovdqu32   [rbx], zmm6
    vmovdqu32   [rbx + rdx], zmm7
    lea         rax, [rbx + rdx * 2]
    vmovdqu32   [rax], zmm1
    vmovdqu32   [rax + rdx], zmm2
    lea         rax, [rax + rdx * 2]
    vmovdqu32   [rax], zmm9
    vmovdqu32   [rax + rdx], zmm5
    lea         rax, [rax + rdx * 2]
    vpternlogd  zmm10, zmm10, zmm10, 0xff
    vmovdqu32   [rax], zmm10
    vpxord      zmm10, zmm10, zmm10
    vmovdqu32   [rax + rdx], zmm10
    add         esi, 16
    cmp         esi, ecx
    jb          9b
.endm

BEGIN am_ring_neighbors
    SAVE_REGS
    mov         rax, rsp
    sub         rsp, F_SIZE + 64
    and         rsp, -64
    mov         [rsp + F_SAVE], rax
    mov         r15, rsp
    mov         r8,  [rdi + X_IDX]
    mov         r11, [rdi + X_START]
    mov         r9,  [rdi + X_RING]
    mov         r10, [rdi + X_NBR]
    mov         r12, rsi
    mov         r14, rdx
    mov         dword ptr [r15 + F_SAVE + 8], 0
    RING_CONSTANTS
    jmp         .Ln_check
    .balign 64
.Ln_vertex:
    mov         eax, [r11 + r12 * 4]
    mov         ecx, [r11 + r12 * 4 + 4]
    sub         ecx, eax
    jz          .Ln_next
    cmp         ecx, 16
    ja          .Ln_wide
    lea         rax, [rax + rax * 2]
    lea         rax, [r9 + rax * 4]
    RING_LOAD   rax, ecx, .Ln_bail
    vmovdqa32   [r15 + F_N], zmm6
    vmovdqa32   [r15 + F_F], zmm1
    vmovdqa32   [r15 + F_C], zmm9
    xor         esi, esi
    xor         r13d, r13d
    xor         ebp, ebp
    .balign 32
.Ln_corner:
    vpcmpeqd    k1{k7}, zmm7, dword ptr [r15 + F_N + rsi * 4]{1to16}
    kmovw       eax, k1
    mov         edx, [r15 + F_C + rsi * 4]
    test        eax, eax
    jz          .Ln_open
    blsr        ebx, eax
    jnz         .Ln_bail
    test        r13d, eax
    jnz         .Ln_bail
    or          r13d, eax
    tzcnt       eax, eax
    mov         [r15 + F_PERM + rsi], al
    test        r10, r10
    jz          .Ln_corner_next
    mov         eax, [r15 + F_F + rax * 4]
    mov         [r10 + rdx * 4], eax
.Ln_corner_next:
    inc         esi
    cmp         esi, ecx
    jb          .Ln_corner
    test        ebp, ebp
    jnz         .Ln_mark_open
    xor         eax, eax
.Ln_walk:
    movzx       eax, byte ptr [r15 + F_PERM + rax]
    dec         ecx
    jz          .Ln_next
    test        eax, eax
    jnz         .Ln_walk
    or          dword ptr [r15 + F_SAVE + 8], RING_MULTI
.Ln_next:
    inc         r12
.Ln_check:
    cmp         r12, r14
    jb          .Ln_vertex
    mov         eax, [r15 + F_SAVE + 8]
.Ln_done:
    mov         rsp, [r15 + F_SAVE]
    RESTORE_REGS
    vzeroupper
    ret
.Ln_open:
    test        r10, r10
    jz          .Ln_stop_open
    mov         dword ptr [r10 + rdx * 4], -1
    mov         ebp, 1
    jmp         .Ln_corner_next
.Ln_mark_open:
    or          dword ptr [r15 + F_SAVE + 8], RING_OPEN
    jmp         .Ln_next
.Ln_stop_open:
    mov         eax, RING_OPEN
    jmp         .Ln_done
.Ln_bail:
    mov         eax, RING_BAIL
    jmp         .Ln_done

.Ln_wide:
    WIDE_LOAD   .Ln_bail
    lea         r13, [rbp + rdx]
    mov         dword ptr [r15 + F_SAVE + 12], 0
    xor         esi, esi
.Ln_wide_corner:
    vpbroadcastd zmm8, [rbp + rsi * 4]
    xor         eax, eax
    xor         ebx, ebx
.Ln_wide_scan:
    vpcmpeqd    k1, zmm8, [r13 + rax * 4]
    kortestw    k1, k1
    jz          .Ln_wide_scan_next
    kmovw       edx, k1
    test        ebx, ebx
    jnz         .Ln_bail
    blsr        ebx, edx
    jnz         .Ln_bail
    tzcnt       edx, edx
    lea         ebx, [rax + rdx + 1]
.Ln_wide_scan_next:
    add         eax, 16
    cmp         eax, ecx
    jb          .Ln_wide_scan
    mov         rdx, [rdi + X_STRIDE]
    lea         rax, [rdx + rdx * 2]
    lea         rax, [rbp + rax * 2]
    test        ebx, ebx
    jz          .Ln_wide_open
    dec         ebx
    add         rdx, rax
    cmp         dword ptr [rdx + rbx * 4], 0
    jne         .Ln_bail
    mov         dword ptr [rdx + rbx * 4], 1
    mov         [rax + rsi * 4], ebx
    mov         rdx, [rdi + X_STRIDE]
    test        r10, r10
    jz          .Ln_wide_next
    lea         rax, [rbp + rdx * 2]
    mov         ebx, [rax + rbx * 4]
    lea         rax, [rbp + rdx * 4]
    mov         edx, [rax + rsi * 4]
    mov         [r10 + rdx * 4], ebx
.Ln_wide_next:
    inc         esi
    cmp         esi, ecx
    jb          .Ln_wide_corner
    cmp         dword ptr [r15 + F_SAVE + 12], 0
    jne         .Ln_mark_open
    mov         rdx, [rdi + X_STRIDE]
    lea         rdx, [rdx + rdx * 2]
    lea         rdx, [rbp + rdx * 2]
    xor         eax, eax
.Ln_wide_walk:
    mov         eax, [rdx + rax * 4]
    dec         ecx
    jz          .Ln_next
    test        eax, eax
    jnz         .Ln_wide_walk
    or          dword ptr [r15 + F_SAVE + 8], RING_MULTI
    jmp         .Ln_next
.Ln_wide_open:
    test        r10, r10
    jz          .Ln_stop_open
    mov         dword ptr [r15 + F_SAVE + 12], 1
    lea         rax, [rbp + rdx * 4]
    mov         edx, [rax + rsi * 4]
    mov         dword ptr [r10 + rdx * 4], -1
    jmp         .Ln_wide_next
FINISH am_ring_neighbors

.macro XFORM at, x, y, z
    vcvtps2pd   zmm12, ymmword ptr [r15 + F_XYZ + \at * 64 + rcx]
    vcvtps2pd   zmm13, ymmword ptr [r15 + F_XYZ + \at * 64 + 64 + rcx]
    vcvtps2pd   zmm14, ymmword ptr [r15 + F_XYZ + \at * 64 + 128 + rcx]
.irp r, 0, 1, 2
    vmulpd      zmm15, zmm12, qword ptr [rdi + X_MAT + \r * 32]{1to8}
    vmulpd      zmm28, zmm13, qword ptr [rdi + X_MAT + \r * 32 + 8]{1to8}
    vmulpd      zmm29, zmm14, qword ptr [rdi + X_MAT + \r * 32 + 16]{1to8}
    vaddpd      zmm15, zmm15, zmm28
    vaddpd      zmm15, zmm15, zmm29
  .if \r == 0
    vaddpd      \x, zmm15, qword ptr [rdi + X_MAT + 24]{1to8}
  .elseif \r == 1
    vaddpd      \y, zmm15, qword ptr [rdi + X_MAT + 56]{1to8}
  .else
    vaddpd      \z, zmm15, qword ptr [rdi + X_MAT + 88]{1to8}
  .endif
.endr
.endm

.macro PICK out, first, second, third, ka, kb
    vmovapd     \out, \first
    vmovapd     \out{\ka}, \second
    vmovapd     \out{\kb}, \third
.endm

.macro PLANE bx, by, bz, cx, cy, cz, ka, kb, ox, oy, oz, nx, ny, nz, kvalid
    PICK        \ox, zmm0, \cx, \bx, \ka, \kb
    PICK        \oy, zmm1, \cy, \by, \ka, \kb
    PICK        \oz, zmm2, \cz, \bz, \ka, \kb
    PICK        zmm12, \bx, zmm0, \cx, \ka, \kb
    PICK        zmm13, \by, zmm1, \cy, \ka, \kb
    PICK        zmm14, \bz, zmm2, \cz, \ka, \kb
    PICK        zmm15, \cx, \bx, zmm0, \ka, \kb
    PICK        zmm28, \cy, \by, zmm1, \ka, \kb
    PICK        zmm29, \cz, \bz, zmm2, \ka, \kb
    vsubpd      zmm12, zmm12, \ox
    vsubpd      zmm13, zmm13, \oy
    vsubpd      zmm14, zmm14, \oz
    vsubpd      zmm15, zmm15, \ox
    vsubpd      zmm28, zmm28, \oy
    vsubpd      zmm29, zmm29, \oz
    vmulpd      \nx, zmm13, zmm29
    vmulpd      zmm30, zmm14, zmm28
    vsubpd      \nx, \nx, zmm30
    vmulpd      \ny, zmm14, zmm15
    vmulpd      zmm30, zmm12, zmm29
    vsubpd      \ny, \ny, zmm30
    vmulpd      \nz, zmm12, zmm28
    vmulpd      zmm30, zmm13, zmm15
    vsubpd      \nz, \nz, zmm30
    vmulpd      zmm12, \nx, \nx
    vmulpd      zmm13, \ny, \ny
    vmulpd      zmm14, \nz, \nz
    vaddpd      zmm12, zmm12, zmm13
    vaddpd      zmm12, zmm12, zmm14
    vsqrtpd     zmm12, zmm12
    vpxord      zmm13, zmm13, zmm13
    vcmppd      \kvalid, zmm13, zmm12, 17
    vdivpd      \nx, \nx, zmm12
    vdivpd      \ny, \ny, zmm12
    vdivpd      \nz, \nz, zmm12
.endm

.macro DOT out, ax, ay, az, bx, by, bz
    vmulpd      \out, \ax, \bx
    vmulpd      zmm13, \ay, \by
    vmulpd      zmm14, \az, \bz
    vaddpd      \out, \out, zmm13
    vaddpd      \out, \out, zmm14
.endm

.balign 64
.Lcoplanar:
    push        r8
    push        rsi
    mov         r8, [rdi + X_VERTS]
    mov         rsi, r15
.irp n, 0, 1, 2, 3
  .if \n == 0
    FETCH       Q_V, zmm16, zmm17, zmm18
  .elseif \n == 1
    FETCH       Q_W, zmm16, zmm17, zmm18
  .elseif \n == 2
    FETCH       Q_O1, zmm16, zmm17, zmm18
  .else
    FETCH       Q_O2, zmm16, zmm17, zmm18
  .endif
    vmovaps     [r15 + F_XYZ + \n * 192], zmm16
    vmovaps     [r15 + F_XYZ + \n * 192 + 64], zmm17
    vmovaps     [r15 + F_XYZ + \n * 192 + 128], zmm18
.endr
    vmovdqa32   zmm12, [r15 + Q_J1]
    vmovdqa32   zmm13, [r15 + Q_J2]
    vpcmpeqd    k1, zmm12, dword ptr [rip + one_d]{1to16}
    vpcmpeqd    k3, zmm13, dword ptr [rip + one_d]{1to16}
    vpsrld      zmm12, zmm12, 1
    vpsrld      zmm13, zmm13, 1
    vptestmd    k2, zmm12, zmm12
    vptestmd    k4, zmm13, zmm13
    xor         ecx, ecx
    xor         ebx, ebx
.Lcoplanar_half:
    XFORM       0, zmm0, zmm1, zmm2
    XFORM       3, zmm3, zmm4, zmm5
    XFORM       6, zmm6, zmm7, zmm8
    XFORM       9, zmm9, zmm10, zmm11
    PLANE       zmm3, zmm4, zmm5, zmm6, zmm7, zmm8, k1, k2, zmm16, zmm17, zmm18, zmm19, zmm20, zmm21, k5
    PLANE       zmm9, zmm10, zmm11, zmm3, zmm4, zmm5, k3, k4, zmm22, zmm23, zmm24, zmm25, zmm26, zmm27, k6
    kandw       k5, k5, k6
    DOT         zmm12, zmm19, zmm20, zmm21, zmm25, zmm26, zmm27
    vpxord      zmm15, zmm15, zmm15
    vcmppd      k5{k5}, zmm15, zmm12, 17
    vsubpd      zmm9, zmm9, zmm16
    vsubpd      zmm10, zmm10, zmm17
    vsubpd      zmm11, zmm11, zmm18
    vsubpd      zmm6, zmm6, zmm22
    vsubpd      zmm7, zmm7, zmm23
    vsubpd      zmm8, zmm8, zmm24
    DOT         zmm12, zmm19, zmm20, zmm21, zmm9, zmm10, zmm11
    DOT         zmm15, zmm25, zmm26, zmm27, zmm6, zmm7, zmm8
    vpandq      zmm12, zmm12, qword ptr [rip + abs_pd]{1to8}
    vpandq      zmm15, zmm15, qword ptr [rip + abs_pd]{1to8}
    vcmppd      k5{k5}, zmm12, qword ptr [rdi + X_TOL]{1to8}, 18
    vcmppd      k5{k5}, zmm15, qword ptr [rdi + X_TOL]{1to8}, 18
    kmovb       eax, k5
    mov         edx, ecx
    shr         edx, 2
    shlx        eax, eax, edx
    or          ebx, eax
    kshiftrw    k1, k1, 8
    kshiftrw    k2, k2, 8
    kshiftrw    k3, k3, 8
    kshiftrw    k4, k4, 8
    add         ecx, 32
    cmp         ecx, 32
    je          .Lcoplanar_half
    pop         rsi
    pop         r8
    ret

.set S_COUNT, F_SAVE + 8
.set S_QUEUE, F_SAVE + 12
.set S_D,     F_SAVE + 16
.set S_NU,    F_SAVE + 20
.set S_PP,    F_SAVE + 24
.set S_PJ,    F_SAVE + 32
.set S_PC,    F_SAVE + 40
.set S_PCP,   F_SAVE + 48
.set S_PM,    F_SAVE + 56
.set S_PMARK, F_SAVE + 64
.set S_PU,    F_SAVE + 72

.balign 32
.Lflush:
    call        .Lcoplanar
    mov         rdx, [rdi + X_COP]
    mov         eax, [r15 + S_QUEUE]
    cmp         eax, 16
    jae         .Lflush_marks
    bzhi        ebx, ebx, eax
.Lflush_marks:
    test        ebx, ebx
    jz          .Lflush_shift
    tzcnt       eax, ebx
    mov         eax, [r15 + Q_ID + rax * 4]
    mov         byte ptr [rdx + rax], 1
    blsr        ebx, ebx
    jmp         .Lflush_marks
.Lflush_shift:
.irp n, Q_V, Q_W, Q_O1, Q_O2, Q_J1, Q_J2, Q_ID
    vmovdqa32   zmm0, [r15 + \n + 64]
    vmovdqa32   [r15 + \n], zmm0
.endr
    sub         dword ptr [r15 + S_QUEUE], 16
    RING_CONSTANTS
    ret

.balign 32
.Lscan_equal:
    xor         ebx, ebx
    xor         r13d, r13d
.Lscan_equal_loop:
    vpcmpeqd    k1, zmm8, [rdx + r13 * 4]
    kortestw    k1, k1
    jz          .Lscan_equal_next
    kmovw       eax, k1
    push        rax
    popcnt      eax, eax
    add         ebx, eax
    pop         rax
    tzcnt       eax, eax
    add         eax, r13d
.Lscan_equal_next:
    add         r13d, 16
    cmp         r13d, ecx
    jb          .Lscan_equal_loop
    ret

.balign 32
.Lscan_below:
    mov         rdx, [r15 + S_PU]
    xor         eax, eax
    xor         r13d, r13d
.Lscan_below_loop:
    vpcmpgtd    k1, zmm8, [rdx + r13 * 4]
    kmovw       ebx, k1
    popcnt      ebx, ebx
    add         eax, ebx
    add         r13d, 16
    cmp         r13d, [r15 + S_NU]
    jb          .Lscan_below_loop
    add         eax, [r15 + S_COUNT]
    ret

BEGIN am_ring_edges
    SAVE_REGS
    mov         rax, rsp
    sub         rsp, F_SIZE + 64
    and         rsp, -64
    mov         [rsp + F_SAVE], rax
    mov         r15, rsp
    vpxord      zmm0, zmm0, zmm0
    xor         eax, eax
.Lg_clear:
    vmovdqa32   [r15 + Q_V + rax], zmm0
    add         eax, 64
    cmp         eax, F_XYZ - Q_V
    jb          .Lg_clear
    mov         r8,  [rdi + X_IDX]
    mov         r11, [rdi + X_START]
    mov         r9,  [rdi + X_RING]
    mov         r10, [rdi + X_EID]
    mov         r12, rsi
    mov         r14, rdx
    mov         qword ptr [r15 + S_COUNT], 0
    RING_CONSTANTS
    jmp         .Lg_check
    .balign 64
.Lg_vertex:
    mov         eax, [r11 + r12 * 4]
    mov         ecx, [r11 + r12 * 4 + 4]
    sub         ecx, eax
    jz          .Lg_next
    cmp         ecx, 16
    ja          .Lg_wide
    lea         rax, [rax + rax * 2]
    lea         rax, [r9 + rax * 4]
    RING_LOAD   rax, ecx, .Lg_bail
    vpcmpgtd    k3{k7}, zmm6, zmm8
    vpcmpgtd    k4{k7}, zmm7, zmm8
    kortestw    k3, k4
    jz          .Lg_next
    kmovw       r13d, k3
    kmovw       ebp, k4
    vmovdqa32   [r15 + F_N], zmm6
    vmovdqa32   [r15 + F_P], zmm7
    vmovdqa32   [r15 + F_J], zmm2
    vmovdqa32   [r15 + F_C], zmm9
    vmovdqa32   [r15 + F_CP], zmm5
    xor         edx, edx
    mov         esi, r13d
    test        esi, esi
    jz          .Lg_matched
.Lg_match:
    tzcnt       ebx, esi
    vpcmpeqd    k1{k7}, zmm7, dword ptr [r15 + F_N + rbx * 4]{1to16}
    kmovw       eax, k1
    test        eax, eax
    jz          .Lg_unmatched
    blsr        ecx, eax
    jnz         .Lg_bail
    test        edx, eax
    jnz         .Lg_bail
    or          edx, eax
    tzcnt       eax, eax
    mov         [r15 + F_M + rbx * 4], eax
.Lg_match_next:
    blsr        esi, esi
    jnz         .Lg_match
.Lg_matched:
    cmp         edx, ebp
    jne         .Lg_retry
    mov         esi, r13d
    mov         ebp, [r15 + S_QUEUE]
    .balign 32
.Lg_emit:
    tzcnt       ebx, esi
    vpcmpd      k2{k3}, zmm6, dword ptr [r15 + F_N + rbx * 4]{1to16}, 1
    kmovw       eax, k2
    popcnt      eax, eax
    add         eax, [r15 + S_COUNT]
    mov         edx, [r15 + F_C + rbx * 4]
    mov         [r10 + rdx * 4], eax
    mov         ecx, [r15 + F_M + rbx * 4]
    test        ecx, ecx
    js          .Lg_emit_next
    mov         edx, [r15 + F_CP + rcx * 4]
    mov         [r10 + rdx * 4], eax
    mov         [r15 + Q_ID + rbp * 4], eax
    lea         eax, [r12 + r12 * 2]
    mov         [r15 + Q_V + rbp * 4], eax
    mov         eax, [r15 + F_N + rbx * 4]
    lea         eax, [rax + rax * 2]
    mov         [r15 + Q_W + rbp * 4], eax
    mov         eax, [r15 + F_P + rbx * 4]
    lea         eax, [rax + rax * 2]
    mov         [r15 + Q_O1 + rbp * 4], eax
    mov         eax, [r15 + F_N + rcx * 4]
    lea         eax, [rax + rax * 2]
    mov         [r15 + Q_O2 + rbp * 4], eax
    mov         eax, [r15 + F_J + rbx * 4]
    mov         [r15 + Q_J1 + rbp * 4], eax
    mov         eax, [r15 + F_J + rcx * 4]
    mov         [r15 + Q_J2 + rbp * 4], eax
    inc         ebp
.Lg_emit_next:
    blsr        esi, esi
    jnz         .Lg_emit
    popcnt      eax, r13d
    add         [r15 + S_COUNT], eax
    mov         [r15 + S_QUEUE], ebp
    cmp         ebp, 16
    jb          .Lg_next
    call        .Lflush
.Lg_next:
    inc         r12
.Lg_check:
    cmp         r12, r14
    jb          .Lg_vertex
    cmp         dword ptr [r15 + S_QUEUE], 0
    je          .Lg_count
    call        .Lflush
.Lg_count:
    mov         eax, [r15 + S_COUNT]
.Lg_done:
    mov         rsp, [r15 + F_SAVE]
    RESTORE_REGS
    vzeroupper
    ret
.Lg_bail:
    mov         rax, -1
    jmp         .Lg_done
.Lg_unmatched:
    vpcmpeqd    k1{k7}, zmm6, dword ptr [r15 + F_N + rbx * 4]{1to16}
    kmovw       eax, k1
    blsr        eax, eax
    jnz         .Lg_bail
    mov         dword ptr [r15 + F_M + rbx * 4], -1
    jmp         .Lg_match_next

.Lg_retry:
    mov         eax, [r11 + r12 * 4]
    mov         ecx, [r11 + r12 * 4 + 4]
    sub         ecx, eax
.Lg_wide:
    mov         [r15 + S_D], ecx
    WIDE_LOAD   .Lg_bail
    lea         rax, [rbp + rdx]
    mov         [r15 + S_PP], rax
    lea         rax, [rax + rdx * 2]
    mov         [r15 + S_PJ], rax
    add         rax, rdx
    mov         [r15 + S_PC], rax
    add         rax, rdx
    mov         [r15 + S_PCP], rax
    add         rax, rdx
    mov         [r15 + S_PM], rax
    add         rax, rdx
    mov         [r15 + S_PMARK], rax
    add         rax, rdx
    mov         [r15 + S_PU], rax
    mov         dword ptr [r15 + S_NU], 0
    xor         esi, esi
.Lh_out:
    mov         eax, [rbp + rsi * 4]
    cmp         eax, r12d
    jle         .Lh_out_next
    vpbroadcastd zmm8, eax
    mov         rdx, [r15 + S_PP]
    call        .Lscan_equal
    cmp         ebx, 1
    ja          .Lg_bail
    jb          .Lh_out_open
    mov         rdx, [r15 + S_PMARK]
    cmp         dword ptr [rdx + rax * 4], 0
    jne         .Lg_bail
    mov         dword ptr [rdx + rax * 4], 1
    mov         rdx, [r15 + S_PM]
    mov         [rdx + rsi * 4], eax
    jmp         .Lh_out_add
.Lh_out_open:
    mov         rdx, rbp
    call        .Lscan_equal
    cmp         ebx, 1
    jne         .Lg_bail
.Lh_out_add:
    mov         rdx, [r15 + S_PU]
    mov         eax, [r15 + S_NU]
    mov         ebx, [rbp + rsi * 4]
    mov         [rdx + rax * 4], ebx
    inc         dword ptr [r15 + S_NU]
.Lh_out_next:
    inc         esi
    cmp         esi, ecx
    jb          .Lh_out
    xor         esi, esi
.Lh_in:
    mov         rdx, [r15 + S_PP]
    mov         eax, [rdx + rsi * 4]
    cmp         eax, r12d
    jle         .Lh_in_next
    mov         rbx, [r15 + S_PMARK]
    cmp         dword ptr [rbx + rsi * 4], 0
    jne         .Lh_in_next
    vpbroadcastd zmm8, eax
    call        .Lscan_equal
    cmp         ebx, 1
    jne         .Lg_bail
    mov         ebx, [rdx + rsi * 4]
    mov         rdx, [r15 + S_PU]
    mov         eax, [r15 + S_NU]
    mov         [rdx + rax * 4], ebx
    inc         dword ptr [r15 + S_NU]
.Lh_in_next:
    inc         esi
    cmp         esi, ecx
    jb          .Lh_in
    mov         eax, [r15 + S_NU]
    test        eax, eax
    jz          .Lg_next
    mov         rdx, [r15 + S_PU]
    vpbroadcastd zmm10, [rip + max_d]
    vmovdqu32   [rdx + rax * 4], zmm10
    xor         esi, esi
.Lh_emit_out:
    mov         eax, [rbp + rsi * 4]
    cmp         eax, r12d
    jle         .Lh_emit_out_next
    vpbroadcastd zmm8, eax
    call        .Lscan_below
    mov         rdx, [r15 + S_PC]
    mov         edx, [rdx + rsi * 4]
    mov         [r10 + rdx * 4], eax
    mov         rdx, [r15 + S_PM]
    mov         ebx, [rdx + rsi * 4]
    test        ebx, ebx
    js          .Lh_emit_out_next
    mov         rdx, [r15 + S_PCP]
    mov         edx, [rdx + rbx * 4]
    mov         [r10 + rdx * 4], eax
    mov         r13d, [r15 + S_QUEUE]
    mov         [r15 + Q_ID + r13 * 4], eax
    lea         eax, [r12 + r12 * 2]
    mov         [r15 + Q_V + r13 * 4], eax
    mov         eax, [rbp + rsi * 4]
    lea         eax, [rax + rax * 2]
    mov         [r15 + Q_W + r13 * 4], eax
    mov         rdx, [r15 + S_PP]
    mov         eax, [rdx + rsi * 4]
    lea         eax, [rax + rax * 2]
    mov         [r15 + Q_O1 + r13 * 4], eax
    mov         eax, [rbp + rbx * 4]
    lea         eax, [rax + rax * 2]
    mov         [r15 + Q_O2 + r13 * 4], eax
    mov         rdx, [r15 + S_PJ]
    mov         eax, [rdx + rsi * 4]
    mov         [r15 + Q_J1 + r13 * 4], eax
    mov         eax, [rdx + rbx * 4]
    mov         [r15 + Q_J2 + r13 * 4], eax
    inc         r13d
    mov         [r15 + S_QUEUE], r13d
    cmp         r13d, 16
    jb          .Lh_emit_out_next
    call        .Lflush
    mov         ecx, [r15 + S_D]
.Lh_emit_out_next:
    inc         esi
    cmp         esi, ecx
    jb          .Lh_emit_out
    xor         esi, esi
.Lh_emit_in:
    mov         rdx, [r15 + S_PP]
    mov         eax, [rdx + rsi * 4]
    cmp         eax, r12d
    jle         .Lh_emit_in_next
    mov         rbx, [r15 + S_PMARK]
    cmp         dword ptr [rbx + rsi * 4], 0
    jne         .Lh_emit_in_next
    vpbroadcastd zmm8, eax
    call        .Lscan_below
    mov         rdx, [r15 + S_PCP]
    mov         edx, [rdx + rsi * 4]
    mov         [r10 + rdx * 4], eax
.Lh_emit_in_next:
    inc         esi
    cmp         esi, ecx
    jb          .Lh_emit_in
    mov         eax, [r15 + S_NU]
    add         [r15 + S_COUNT], eax
    jmp         .Lg_next
FINISH am_ring_edges

BEGIN am_edge_offsets
    push        rbx
    SPLIT3_CONSTANTS
    vmovd       xmm31, r8d
    test        rdx, rdx
    jz          .Lo_done
    .balign 32
.Lo_loop:
    vmovdqu32   zmm12, [rdi]
    vmovdqu32   zmm13, [rdi + 64]
    vmovdqu32   zmm14, [rdi + 128]
    SPLIT3      zmm0, zmm1, zmm2, zmm12, zmm13, zmm14
    vpminud     zmm3, zmm0, zmm1
    vpminud     zmm4, zmm1, zmm2
    vpminud     zmm5, zmm2, zmm0
    vpsrld      zmm3, zmm3, xmm31
    vpsrld      zmm4, zmm4, xmm31
    vpsrld      zmm5, zmm5, xmm31
.irp n, 1, 2, 3
    kxnorw      k\n, k\n, k\n
.endr
    vpxord      zmm6, zmm6, zmm6
    vpxord      zmm7, zmm7, zmm7
    vpxord      zmm8, zmm8, zmm8
    vpgatherdd  zmm6{k1}, [rcx + zmm3 * 4]
    vpgatherdd  zmm7{k2}, [rcx + zmm4 * 4]
    vpgatherdd  zmm8{k3}, [rcx + zmm5 * 4]
    JOIN3       zmm0, zmm1, zmm2, zmm6, zmm7, zmm8
    vpaddd      zmm0, zmm0, [rsi]
    vpaddd      zmm1, zmm1, [rsi + 64]
    vpaddd      zmm2, zmm2, [rsi + 128]
    vmovdqu32   [rsi], zmm0
    vmovdqu32   [rsi + 64], zmm1
    vmovdqu32   [rsi + 128], zmm2
    add         rdi, 192
    add         rsi, 192
    dec         rdx
    jnz         .Lo_loop
.Lo_done:
    pop         rbx
    vzeroupper
    ret
FINISH am_edge_offsets

BEGIN am_union_init
    SPLIT3_CONSTANTS
    vpbroadcastd zmm10, edx
    vpaddd      zmm10, zmm10, [rip + iota_16]
    vpbroadcastd zmm11, [rip + long_16]
    test        rcx, rcx
    jz          .Lui_done
    .balign 32
.Lui_loop:
    vmovdqu32   zmm12, [rdi]
    vmovdqu32   zmm13, [rdi + 64]
    vmovdqu32   zmm14, [rdi + 128]
    SPLIT3      zmm0, zmm1, zmm2, zmm12, zmm13, zmm14
    vpminud     zmm0, zmm0, zmm1
    vpminud     zmm2, zmm2, zmm10
    vpminud     zmm0, zmm0, zmm2
    vmovdqu32   [rsi], zmm0
    vpaddd      zmm10, zmm10, zmm11
    add         rdi, 192
    add         rsi, 64
    dec         rcx
    jnz         .Lui_loop
.Lui_done:
    vzeroupper
    ret
FINISH am_union_init

BEGIN am_union_faces
    push        rbx
    lea         rax, [rdx + rdx * 2]
    lea         rdi, [rdi + rax * 4]
    cmp         rdx, rcx
    jae         .Lu_done
    .balign 32
.Lu_face:
    mov         r8d, edx
.irp n, 0, 4, 8
    mov         r9d, [rdi + \n]
    cmp         r9d, edx
    jae         4f
1:
    mov         eax, [rsi + r8 * 4]
    cmp         eax, r8d
    je          2f
    mov         ebx, [rsi + rax * 4]
    mov         [rsi + r8 * 4], ebx
    mov         r8d, ebx
    cmp         eax, ebx
    jne         1b
2:
    mov         eax, [rsi + r9 * 4]
    cmp         eax, r9d
    je          3f
    mov         ebx, [rsi + rax * 4]
    mov         [rsi + r9 * 4], ebx
    mov         r9d, ebx
    cmp         eax, ebx
    jne         2b
3:
    cmp         r8d, r9d
    je          4f
    mov         eax, r8d
    mov         ebx, r9d
    cmova       eax, r9d
    cmova       ebx, r8d
    mov         r8d, eax
    mov         r9d, ebx
    mov         eax, r9d
    lock cmpxchg [rsi + r9 * 4], r8d
    jne         1b
4:
.endr
    add         rdi, 12
    inc         rdx
    cmp         rdx, rcx
    jb          .Lu_face
.Lu_done:
    pop         rbx
    ret
FINISH am_union_faces

BEGIN am_union_corners
    push        rbx
    cmp         rdx, rcx
    jae         .Lk_done
    lea         rax, [rdx + rdx * 2]
    lea         rdi, [rdi + rax * 4]
    .balign 32
.Lk_face:
    mov         r8d, [rdi]
.irp n, 4, 8
    mov         r9d, [rdi + \n]
1:
    mov         eax, [rsi + r8 * 4]
    cmp         eax, r8d
    je          2f
    mov         ebx, [rsi + rax * 4]
    mov         [rsi + r8 * 4], ebx
    mov         r8d, ebx
    cmp         eax, ebx
    jne         1b
2:
    mov         eax, [rsi + r9 * 4]
    cmp         eax, r9d
    je          3f
    mov         ebx, [rsi + rax * 4]
    mov         [rsi + r9 * 4], ebx
    mov         r9d, ebx
    cmp         eax, ebx
    jne         2b
3:
    cmp         r8d, r9d
    je          4f
    mov         eax, r8d
    mov         ebx, r9d
    cmova       eax, r9d
    cmova       ebx, r8d
    mov         r8d, eax
    mov         r9d, ebx
    mov         eax, r9d
    lock cmpxchg [rsi + r9 * 4], r8d
    jne         1b
4:
.endr
    add         rdi, 12
    inc         rdx
    cmp         rdx, rcx
    jb          .Lk_face
.Lk_done:
    pop         rbx
    ret
FINISH am_union_corners

.set V_XYZ,  192
.set V_C,    V_XYZ + 9 * 64
.set V_H,    V_C + 3 * 64
.set V_SAVE, V_H + 3 * 64
.set V_SIZE, V_SAVE + 64

.macro WIDEN reg, at, half
    vcvtps2pd   \reg, ymmword ptr [r15 + \at + \half]
.endm

.macro CROSS_SUM out, ay, az, by, bz, cy, cz
    vmulpd      zmm12, \ay, \bz
    vmulpd      zmm13, \az, \by
    vsubpd      zmm12, zmm12, zmm13
    vmulpd      zmm13, \by, \cz
    vmulpd      zmm14, \bz, \cy
    vsubpd      zmm13, zmm13, zmm14
    vaddpd      zmm12, zmm12, zmm13
    vmulpd      zmm13, \cy, \az
    vmulpd      zmm14, \cz, \ay
    vsubpd      zmm13, zmm13, zmm14
    vaddpd      zmm12, zmm12, zmm13
    vcvtpd2ps   \out, zmm12
.endm

.macro FACET_HALF half, inv, sx, sy, sz, kzero
    WIDEN       zmm0, V_C, \half
    WIDEN       zmm1, V_C + 64, \half
    WIDEN       zmm2, V_C + 128, \half
    vmulpd      zmm0, zmm0, zmm0
    vmulpd      zmm1, zmm1, zmm1
    vmulpd      zmm2, zmm2, zmm2
    vaddpd      zmm0, zmm0, zmm1
    vaddpd      zmm0, zmm0, zmm2
    vsqrtpd     zmm0, zmm0
    vcmppd      \kzero, zmm0, qword ptr [rip + tiny_pd]{1to8}, 17
    vbroadcastsd zmm1, [rip + one_pd]
    vdivpd      zmm1, zmm1, zmm0
    vcvtpd2ps   \inv, zmm1
    WIDEN       zmm0, V_XYZ, \half
    WIDEN       zmm1, V_XYZ + 64, \half
    WIDEN       zmm2, V_XYZ + 128, \half
    WIDEN       zmm3, V_XYZ + 192, \half
    WIDEN       zmm4, V_XYZ + 256, \half
    WIDEN       zmm5, V_XYZ + 320, \half
    WIDEN       zmm9, V_XYZ + 384, \half
    WIDEN       zmm10, V_XYZ + 448, \half
    WIDEN       zmm11, V_XYZ + 512, \half
    CROSS_SUM   \sx, zmm1, zmm2, zmm4, zmm5, zmm10, zmm11
    CROSS_SUM   \sy, zmm2, zmm0, zmm5, zmm3, zmm11, zmm9
    CROSS_SUM   \sz, zmm0, zmm1, zmm3, zmm4, zmm9, zmm10
.endm

BEGIN am_volume
    SAVE_REGS
    mov         rax, rsp
    sub         rsp, V_SIZE + 64
    and         rsp, -64
    mov         [rsp + V_SAVE], rax
    mov         r15, rsp
    mov         r10, rdi
    mov         r11, rdx
    mov         rbp, rcx
    mov         r12, r8
    mov         r13, r9
    mov         r8, rsi
    test        r11, r11
    jz          .Lvol_done
    SPLIT3_CONSTANTS
    .balign 64
.Lvol_group:
    vmovdqu32   zmm12, [r10]
    vmovdqu32   zmm13, [r10 + 64]
    vmovdqu32   zmm14, [r10 + 128]
    SPLIT3      zmm0, zmm1, zmm2, zmm12, zmm13, zmm14
    vpaddd      zmm3, zmm0, zmm0
    vpaddd      zmm4, zmm1, zmm1
    vpaddd      zmm5, zmm2, zmm2
    vpaddd      zmm0, zmm0, zmm3
    vpaddd      zmm1, zmm1, zmm4
    vpaddd      zmm2, zmm2, zmm5
    vmovdqa32   [r15], zmm0
    vmovdqa32   [r15 + 64], zmm1
    vmovdqa32   [r15 + 128], zmm2
    mov         rsi, r15
    FETCH       0, zmm22, zmm23, zmm24
    FETCH       64, zmm25, zmm26, zmm27
    FETCH       128, zmm28, zmm29, zmm30
    vsubps      zmm0, zmm25, zmm22
    vsubps      zmm1, zmm26, zmm23
    vsubps      zmm2, zmm27, zmm24
    vsubps      zmm3, zmm28, zmm22
    vsubps      zmm4, zmm29, zmm23
    vsubps      zmm5, zmm30, zmm24
    vmulps      zmm6, zmm1, zmm5
    vmulps      zmm12, zmm2, zmm4
    vmulps      zmm7, zmm2, zmm3
    vmulps      zmm13, zmm0, zmm5
    vmulps      zmm8, zmm0, zmm4
    vmulps      zmm14, zmm1, zmm3
    vsubps      zmm6, zmm6, zmm12
    vsubps      zmm7, zmm7, zmm13
    vsubps      zmm8, zmm8, zmm14
    vsubps      zmm9, zmm22, dword ptr [rbp]{1to16}
    vsubps      zmm10, zmm23, dword ptr [rbp + 4]{1to16}
    vsubps      zmm11, zmm24, dword ptr [rbp + 8]{1to16}
    vmulps      zmm12, zmm6, zmm6
    vmulps      zmm13, zmm7, zmm7
    vmulps      zmm14, zmm8, zmm8
    vaddps      zmm13, zmm13, zmm14
    vaddps      zmm12, zmm12, zmm13
    vxorps      xmm15, xmm15, xmm15
    vcmpps      k1, zmm15, zmm12, 17
    vsqrtps     zmm13, zmm12
    vmovaps     zmm0, zmm6
    vmovaps     zmm1, zmm7
    vmovaps     zmm2, zmm8
    vdivps      zmm0{k1}, zmm6, zmm13
    vdivps      zmm1{k1}, zmm7, zmm13
    vdivps      zmm2{k1}, zmm8, zmm13
    vmulps      zmm13, zmm13, dword ptr [rip + half_ps]{1to16}
    vmulps      zmm0, zmm0, zmm9
    vmulps      zmm1, zmm1, zmm10
    vmulps      zmm2, zmm2, zmm11
    vaddps      zmm0, zmm0, zmm1
    vaddps      zmm0, zmm0, zmm2
    vmulps      zmm0, zmm13, zmm0
    vdivps      zmm0, zmm0, dword ptr [rip + three_ps]{1to16}
    vmovups     [r12], zmm0
    add         r12, 64
    test        r13, r13
    jz          .Lvol_next
    vmovaps     [r15 + V_XYZ], zmm22
    vmovaps     [r15 + V_XYZ + 64], zmm23
    vmovaps     [r15 + V_XYZ + 128], zmm24
    vmovaps     [r15 + V_XYZ + 192], zmm25
    vmovaps     [r15 + V_XYZ + 256], zmm26
    vmovaps     [r15 + V_XYZ + 320], zmm27
    vmovaps     [r15 + V_XYZ + 384], zmm28
    vmovaps     [r15 + V_XYZ + 448], zmm29
    vmovaps     [r15 + V_XYZ + 512], zmm30
    vmovaps     [r15 + V_C], zmm6
    vmovaps     [r15 + V_C + 64], zmm7
    vmovaps     [r15 + V_C + 128], zmm8
    vmovaps     [r15 + V_H], zmm9
    vmovaps     [r15 + V_H + 64], zmm10
    vmovaps     [r15 + V_H + 128], zmm11
    FACET_HALF  0, ymm22, ymm23, ymm24, ymm25, k1
    FACET_HALF  32, ymm26, ymm27, ymm28, ymm29, k2
    vinsertf32x8 zmm22, zmm22, ymm26, 1
    vinsertf32x8 zmm23, zmm23, ymm27, 1
    vinsertf32x8 zmm24, zmm24, ymm28, 1
    vinsertf32x8 zmm25, zmm25, ymm29, 1
    kunpckbw    k1, k2, k1
    knotw       k1, k1
    vmulps      zmm0{k1}{z}, zmm22, [r15 + V_C]
    vmulps      zmm1{k1}{z}, zmm22, [r15 + V_C + 64]
    vmulps      zmm2{k1}{z}, zmm22, [r15 + V_C + 128]
    vmulps      zmm3, zmm0, zmm23
    vmulps      zmm4, zmm1, zmm24
    vmulps      zmm5, zmm2, zmm25
    vaddps      zmm3, zmm3, zmm4
    vaddps      zmm3, zmm3, zmm5
    vmulps      zmm3, zmm3, dword ptr [rip + half_ps]{1to16}
    vmulps      zmm0, zmm0, [r15 + V_H]
    vmulps      zmm1, zmm1, [r15 + V_H + 64]
    vmulps      zmm2, zmm2, [r15 + V_H + 128]
    vaddps      zmm0, zmm0, zmm1
    vaddps      zmm0, zmm0, zmm2
    vmulps      zmm0, zmm3, zmm0
    vdivps      zmm0, zmm0, dword ptr [rip + three_ps]{1to16}
    vmovups     [r13], zmm0
    add         r13, 64
.Lvol_next:
    add         r10, 192
    dec         r11
    jnz         .Lvol_group
.Lvol_done:
    mov         rsp, [r15 + V_SAVE]
    RESTORE_REGS
    vzeroupper
    ret
FINISH am_volume

BEGIN am_transform
    SPLIT3_CONSTANTS
    test        rdx, rdx
    jz          .Lt_done
    .balign 32
.Lt_loop:
    vmovups     zmm12, [rdi]
    vmovups     zmm13, [rdi + 64]
    vmovups     zmm14, [rdi + 128]
    SPLIT3      zmm3, zmm4, zmm5, zmm12, zmm13, zmm14
.irp r, 0, 1, 2
    vmulps      zmm\r, zmm3, dword ptr [rcx + \r * 16]{1to16}
    vmulps      zmm6, zmm4, dword ptr [rcx + \r * 16 + 4]{1to16}
    vmulps      zmm7, zmm5, dword ptr [rcx + \r * 16 + 8]{1to16}
    vaddps      zmm\r, zmm\r, zmm6
    vaddps      zmm\r, zmm\r, zmm7
    vaddps      zmm\r, zmm\r, dword ptr [rcx + \r * 16 + 12]{1to16}
.endr
    JOIN3       zmm8, zmm9, zmm10, zmm0, zmm1, zmm2
    vmovups     [rsi], zmm8
    vmovups     [rsi + 64], zmm9
    vmovups     [rsi + 128], zmm10
    add         rdi, 192
    add         rsi, 192
    dec         rdx
    jnz         .Lt_loop
.Lt_done:
    vzeroupper
    ret
FINISH am_transform

.set R_A_ID,   32
.set R_B_ID,   36
.set R_EDGE_A, 40
.set R_EDGE_B, 44

.set H_LINES,  0
.set H_COUNT,  8
.set H_TABLE,  16
.set H_MASK,   24
.set H_NEXT,   32
.set H_FLAT,   40
.set H_POINTS, 48
.set H_LOOPS,  56

.macro LINE_KEY edge, vertex, bail
    mov         eax, [rdx + \edge]
    mov         ecx, [rdx + \vertex]
    test        eax, eax
    js          6f
    test        ecx, ecx
    jns         \bail
    jmp         7f
6:
    test        ecx, ecx
    js          \bail
    mov         eax, ecx
    or          eax, 0x80000000
7:
    xor         ebx, ebx
    crc32       ebx, eax
    and         ebx, r11d
.endm

BEGIN am_chain
    SAVE_REGS
    mov         r8,  [rdi + H_LINES]
    mov         r9,  [rdi + H_COUNT]
    mov         r10, [rdi + H_TABLE]
    mov         r11, [rdi + H_MASK]
    mov         r12, [rdi + H_NEXT]
    vpternlogd  zmm0, zmm0, zmm0, 0xff
    lea         rcx, [r11 * 8 + 8]
    xor         eax, eax
.Lc2_clear:
    vmovdqu64   [r10 + rax], zmm0
    add         rax, 64
    cmp         rax, rcx
    jb          .Lc2_clear
    mov         rdx, r8
    xor         esi, esi
    .balign 32
.Lc2_insert:
    LINE_KEY    R_EDGE_A, R_A_ID, .Lc2_bail
.Lc2_insert_probe:
    mov         ecx, [r10 + rbx * 8 + 4]
    cmp         ecx, -1
    jne         .Lc2_insert_taken
    mov         [r10 + rbx * 8], esi
    mov         [r10 + rbx * 8 + 4], eax
    add         rdx, REC
    inc         esi
    cmp         esi, r9d
    jb          .Lc2_insert
    mov         rdx, r8
    xor         esi, esi
    .balign 32
.Lc2_find:
    LINE_KEY    R_EDGE_B, R_B_ID, .Lc2_bail
.Lc2_find_probe:
    mov         rcx, [r10 + rbx * 8]
    mov         rbp, rcx
    shr         rbp, 32
    cmp         ebp, eax
    jne         .Lc2_find_other
    mov         [r12 + rsi * 4], ecx
    add         rdx, REC
    inc         esi
    cmp         esi, r9d
    jb          .Lc2_find
    mov         r10, [rdi + H_FLAT]
    mov         r11, [rdi + H_POINTS]
    mov         r14, [rdi + H_LOOPS]
    xor         r15d, r15d
    xor         esi, esi
    push        rdi
    .balign 32
.Lc2_seed:
    mov         eax, [r12 + rsi * 4]
    test        eax, eax
    js          .Lc2_seed_next
    mov         eax, esi
    mov         rbx, -1
    xor         ebp, ebp
    xor         edi, edi
.Lc2_measure:
    lea         rcx, [rax * 8]
    sub         rcx, rax
    lea         rcx, [r8 + rcx * 8]
    movsxd      rdx, dword ptr [rcx + R_EDGE_A]
    test        rdx, rdx
    js          .Lc2_vertex_key
    bts         rdx, 63
.Lc2_measured:
    cmp         rdx, rbx
    cmovb       rbx, rdx
    cmovb       ebp, eax
    inc         edi
    mov         ecx, [r12 + rax * 4]
    mov         edx, ecx
    or          edx, 0x80000000
    mov         [r12 + rax * 4], edx
    mov         eax, ecx
    cmp         ecx, esi
    je          .Lc2_emit
    mov         edx, [r12 + rcx * 4]
    test        edx, edx
    jns         .Lc2_measure
    pop         rdi
    jmp         .Lc2_bail
.Lc2_vertex_key:
    movsxd      rdx, dword ptr [rcx + R_EDGE_B]
    inc         rdx
    shl         rdx, 31
    mov         ecx, [rcx + R_A_ID]
    or          rdx, rcx
    jmp         .Lc2_measured
.Lc2_emit:
    mov         [r14], rbx
    mov         [r14 + 8], r15d
    mov         r13d, r15d
    .balign 32
.Lc2_point:
    mov         eax, ebp
    lea         rcx, [rax * 8]
    sub         rcx, rax
    lea         rcx, [r8 + rcx * 8]
    vmovups     xmm0, [rcx]
    mov         edx, r15d
    shl         rdx, 4
    vmovups     [r11 + rdx], xmm0
    mov         edx, [rcx + R_EDGE_A]
    mov         ebp, [r12 + rax * 4]
    and         ebp, 0x7fffffff
    mov         ecx, 1
    test        edx, edx
    js          .Lc2_keep
    movzx       edx, byte ptr [r10 + rdx]
    xor         ecx, edx
.Lc2_keep:
    add         r15d, ecx
    dec         edi
    jnz         .Lc2_point
    mov         eax, r15d
    sub         eax, r13d
    mov         [r14 + 12], eax
    add         r14, 16
.Lc2_seed_next:
    inc         esi
    cmp         esi, r9d
    jb          .Lc2_seed
    pop         rdi
    mov         rax, r14
    sub         rax, [rdi + H_LOOPS]
    shr         rax, 4
.Lc2_done:
    RESTORE_REGS
    vzeroupper
    ret
.Lc2_insert_taken:
    cmp         ecx, eax
    je          .Lc2_bail
    inc         ebx
    and         ebx, r11d
    jmp         .Lc2_insert_probe
.Lc2_find_other:
    cmp         ebp, -1
    je          .Lc2_bail
    inc         ebx
    and         ebx, r11d
    jmp         .Lc2_find_probe
.Lc2_bail:
    mov         rax, -1
    jmp         .Lc2_done
FINISH am_chain

BEGIN am_heights
    SPLIT3_CONSTANTS
    test        rdx, rdx
    jz          .Lz_done
    .balign 32
.Lz_loop:
    vmovups     zmm12, [rdi]
    vmovups     zmm13, [rdi + 64]
    vmovups     zmm14, [rdi + 128]
    SPLIT3      zmm3, zmm4, zmm5, zmm12, zmm13, zmm14
.irp half, 0, 64
    vcvtps2pd   zmm0, ymm3
    vcvtps2pd   zmm1, ymm4
    vcvtps2pd   zmm2, ymm5
    vmulpd      zmm0, zmm0, qword ptr [rcx]{1to8}
    vmulpd      zmm1, zmm1, qword ptr [rcx + 8]{1to8}
    vmulpd      zmm2, zmm2, qword ptr [rcx + 16]{1to8}
    vaddpd      zmm0, zmm0, zmm1
    vaddpd      zmm0, zmm0, zmm2
    vaddpd      zmm0, zmm0, qword ptr [rcx + 24]{1to8}
    vmovupd     [rsi + \half], zmm0
  .if \half == 0
    vextractf32x8 ymm3, zmm3, 1
    vextractf32x8 ymm4, zmm4, 1
    vextractf32x8 ymm5, zmm5, 1
  .endif
.endr
    add         rdi, 192
    add         rsi, 128
    dec         rdx
    jnz         .Lz_loop
.Lz_done:
    vzeroupper
    ret
FINISH am_heights

BEGIN am_transformed_bounds
    SPLIT3_CONSTANTS
    vbroadcastss zmm0, [rip + pos_inf]
    vcvtps2pd   zmm24, ymm0
    vmovapd     zmm25, zmm24
    vmovapd     zmm26, zmm24
    vbroadcastss zmm0, [rip + neg_inf]
    vcvtps2pd   zmm27, ymm0
    vmovapd     zmm28, zmm27
    vmovapd     zmm29, zmm27
    .balign 32
.Lq_loop:
    vmovups     zmm12, [rdi]
    vmovups     zmm13, [rdi + 64]
    vmovups     zmm14, [rdi + 128]
    SPLIT3      zmm3, zmm4, zmm5, zmm12, zmm13, zmm14
.irp half, 0, 1
    vcvtps2pd   zmm0, ymm3
    vcvtps2pd   zmm1, ymm4
    vcvtps2pd   zmm2, ymm5
  .irp r, 0, 1, 2
    vmulpd      zmm6, zmm0, qword ptr [rdx + \r * 32]{1to8}
    vmulpd      zmm7, zmm1, qword ptr [rdx + \r * 32 + 8]{1to8}
    vmulpd      zmm8, zmm2, qword ptr [rdx + \r * 32 + 16]{1to8}
    vaddpd      zmm6, zmm6, zmm7
    vaddpd      zmm6, zmm6, zmm8
    vaddpd      zmm6, zmm6, qword ptr [rdx + \r * 32 + 24]{1to8}
    .if \r == 0
    vminpd      zmm24, zmm6, zmm24
    vmaxpd      zmm27, zmm6, zmm27
    .elseif \r == 1
    vminpd      zmm25, zmm6, zmm25
    vmaxpd      zmm28, zmm6, zmm28
    .else
    vminpd      zmm26, zmm6, zmm26
    vmaxpd      zmm29, zmm6, zmm29
    .endif
  .endr
  .if \half == 0
    vextractf32x8 ymm3, zmm3, 1
    vextractf32x8 ymm4, zmm4, 1
    vextractf32x8 ymm5, zmm5, 1
  .endif
.endr
    add         rdi, 192
    dec         rsi
    jnz         .Lq_loop
    vmovupd     [rcx], zmm24
    vmovupd     [rcx + 64], zmm25
    vmovupd     [rcx + 128], zmm26
    vmovupd     [rcx + 192], zmm27
    vmovupd     [rcx + 256], zmm28
    vmovupd     [rcx + 320], zmm29
    vzeroupper
    ret
FINISH am_transformed_bounds

BEGIN am_face_bounds
    push        rbx
    push        rbp
    push        r12
    mov         r12, rsp
    sub         rsp, 256
    and         rsp, -64
    mov         r9, r8
    mov         r8, rsi
    mov         r10, rdi
    mov         r11, rdx
    mov         rbp, rcx
    SPLIT3_CONSTANTS
    vbroadcastss zmm24, [rip + pos_inf]
    vmovaps     zmm25, zmm24
    vmovaps     zmm26, zmm24
    vbroadcastss zmm27, [rip + neg_inf]
    vmovaps     zmm28, zmm27
    vmovaps     zmm29, zmm27
    mov         rsi, rsp
    .balign 32
.Lj_group:
    vmovdqu32   zmm12, [r10]
    vmovdqu32   zmm13, [r10 + 64]
    vmovdqu32   zmm14, [r10 + 128]
    SPLIT3      zmm0, zmm1, zmm2, zmm12, zmm13, zmm14
    vpaddd      zmm3, zmm0, zmm0
    vpaddd      zmm4, zmm1, zmm1
    vpaddd      zmm5, zmm2, zmm2
    vpaddd      zmm0, zmm0, zmm3
    vpaddd      zmm1, zmm1, zmm4
    vpaddd      zmm2, zmm2, zmm5
    vmovdqa32   [rsi], zmm0
    vmovdqa32   [rsi + 64], zmm1
    vmovdqa32   [rsi + 128], zmm2
.irp n, 0, 64, 128
    FETCH       \n, zmm8, zmm9, zmm10
  .irp r, 0, 1, 2
    vmulps      zmm0, zmm8, dword ptr [rbp + \r * 16]{1to16}
    vmulps      zmm1, zmm9, dword ptr [rbp + \r * 16 + 4]{1to16}
    vmulps      zmm2, zmm10, dword ptr [rbp + \r * 16 + 8]{1to16}
    vaddps      zmm0, zmm0, zmm1
    vaddps      zmm0, zmm0, zmm2
    vaddps      zmm0, zmm0, dword ptr [rbp + \r * 16 + 12]{1to16}
    .if \r == 0
    vminps      zmm24, zmm0, zmm24
    vmaxps      zmm27, zmm0, zmm27
    .elseif \r == 1
    vminps      zmm25, zmm0, zmm25
    vmaxps      zmm28, zmm0, zmm28
    .else
    vminps      zmm26, zmm0, zmm26
    vmaxps      zmm29, zmm0, zmm29
    .endif
  .endr
.endr
    add         r10, 192
    dec         r11
    jnz         .Lj_group
    vmovups     [r9], zmm24
    vmovups     [r9 + 64], zmm25
    vmovups     [r9 + 128], zmm26
    vmovups     [r9 + 192], zmm27
    vmovups     [r9 + 256], zmm28
    vmovups     [r9 + 320], zmm29
    mov         rsp, r12
    pop         r12
    pop         rbp
    pop         rbx
    vzeroupper
    ret
FINISH am_face_bounds
.section .note.GNU-stack, "", @progbits
#endif
