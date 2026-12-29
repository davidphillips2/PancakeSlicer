#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__)
.intel_syntax noprefix
.text
.globl pancake_queue_descend
.hidden pancake_queue_descend
.type pancake_queue_descend,@function
.p2align 5
pancake_queue_descend:
    mov rax,rdx
    push rbx
    lea rbx,[rsi-6]
    sub rsi,2
.p2align 5
.Lpair:
    lea r8,[rax*4]
    cmp r8,rbx
    jge .Lsingle
    mov r11,rax
    shl r11,4
    lea r9,[rdi+r11*2]
    lea r10,[rdi+r11*4]
    mov rcx,[r9+32]
    sub rcx,[r9+16]
    mov rdx,[r10+64]
    sub rdx,[r10+48]
    mov r8,[r10+96]
    sub r8,[r10+80]
    lea r9,[rcx+4]
    cmp r9,8
    jbe .Lout
    lea r9,[rdx+4]
    cmp r9,8
    jbe .Lsingle
    lea r9,[r8+4]
    cmp r9,8
    jbe .Lsingle
    lea r10,[rdi+r11]
    xor r9d,r9d
    lea r11,[rax*2+2]
    test rcx,rcx
    setg r9b
    cmovg r8,rdx
    sub r11,r9
    xor r9d,r9d
    lea rax,[r11*2+2]
    test r8,r8
    setg r9b
    sub rax,r9
    shl r11,4
    mov rcx,rax
    shl rcx,4
    movdqu xmm0,[rdi+r11]
    movdqu xmm1,[rdi+rcx]
    movdqu [r10],xmm0
    movdqu [rdi+r11],xmm1
    jmp .Lpair
.p2align 4
.Lsingle:
    lea r8,[rax*2]
    cmp r8,rsi
    jge .Lout
    mov r11,rax
    shl r11,4
    lea r9,[rdi+r11*2]
    mov rcx,[r9+32]
    sub rcx,[r9+16]
    lea rdx,[rcx+4]
    cmp rdx,8
    jbe .Lout
    xor edx,edx
    lea r8,[rax*2+2]
    test rcx,rcx
    setg dl
    sub r8,rdx
    mov rax,r8
    shl r8,4
    movdqu xmm0,[rdi+r8]
    movdqu [rdi+r11],xmm0
    jmp .Lsingle
.Lout:
    pop rbx
    ret
.size pancake_queue_descend,.-pancake_queue_descend
.section .note.GNU-stack,"",@progbits
#endif
