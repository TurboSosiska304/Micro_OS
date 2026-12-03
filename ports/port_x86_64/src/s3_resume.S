/*
 * Micro OS — S3 resume context save (x86-64).
 *
 * Saves callee-saved registers, RSP, RIP (return address), RBP, RFLAGS
 * into the fixed S3 context at S3_WAKE_CTX_PHYS (0xA000). Returns 0 on
 * save; the S3 trampoline restores and jumps to the saved RIP with RAX=1,
 * so the caller sees a return of 1 after a real resume.
 */
.section .text
.global port_x86_64_s3_save
.type port_x86_64_s3_save, @function
port_x86_64_s3_save:
    movabs $0xA000, %r11
    mov %rbx, 0x20(%r11)
    mov %rbp, 0x18(%r11)
    mov %r12, 0x28(%r11)
    mov %r13, 0x30(%r11)
    mov %r14, 0x38(%r11)
    mov %r15, 0x40(%r11)
    lea 8(%rsp), %rax
    mov %rax, 0x08(%r11)    /* rsp before call */
    mov (%rsp), %rax
    mov %rax, 0x10(%r11)    /* rip = return address */
    pushfq
    pop %rax
    mov %rax, 0x48(%r11)    /* rflags */
    xor %eax, %eax
    ret
.size port_x86_64_s3_save, . - port_x86_64_s3_save

.section .note.GNU-stack, "", @progbits
