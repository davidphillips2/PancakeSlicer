#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.text
.globl pancake_adjust_x
.hidden pancake_adjust_x
.type pancake_adjust_x,@function
.p2align 5
pancake_adjust_x:
    push rbx
    mov r8,rdx
    mov r9,0x8000000000000000
    mov eax,1
    test rdi,rdi
    jz .Ldone
.p2align 5
.Ledge:
    mov r10,rdi
    mov rdi,[rdi+48]
    mov r11,rsi
    sub r11,[r10+8]
    pxor xmm0,xmm0
    cvtsi2sd xmm0,r11
    mulsd xmm0,[r10+40]
    mov [r8],r10
    lea r11,[r8+8]
    cmp [r10+24],rsi
    cmove r8,r11
    cvtsd2si r11,xmm0
    mov rbx,[r10]
    add r11,rbx
    cmp rbx,[r10+16]
    cmove r11,rbx
    cmp [r10+24],rsi
    cmove r11,[r10+16]
    mov [r10+32],r11
    xor r10d,r10d
    cmp r9,r11
    cmovg eax,r10d
    mov r9,r11
    test rdi,rdi
    jnz .Ledge
.Ldone:
    sub r8,rdx
    shr r8,3
    mov [rcx],r8
    pop rbx
    ret
.size pancake_adjust_x,.-pancake_adjust_x
.section .note.GNU-stack,"",@progbits
#endif
