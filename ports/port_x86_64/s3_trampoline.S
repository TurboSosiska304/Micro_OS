/*
 * Micro OS — the S3 resume trampoline of the x86-64 port.
 *
 * The CPU wakes from S3 in real mode at the physical address the FACS
 * FirmwareWakingVector names. This page is that address (0x9000): it
 * raises the processor 16->32->64 like the AP trampoline, restores the
 * saved context at 0xA000 (GDT/IDT, CR3/CR4/CR0, EFER MSRs, segments,
 * callee-saved registers, RSP/RBP/RFLAGS) and jumps to the saved RIP with
 * RAX=1 so that port_x86_64_s3_save() returns 1 inside suspend_enter().
 *
 * Breadcrumbs at context+0xBC: bit0=16, bit1=32, bit2=64, bit3=jumped.
 * The context layout is kept in sync with struct s3_resume_ctx in
 * port_x86_64.c (packed).
 */
.section .text, "ax", @progbits
.code16
.global s3_start
.type s3_start, @function
s3_start:
    cli
    cld

    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    /* Breadcrumb: reached 16-bit real mode. */
    movl $0x00000001, 0xA0BC

    /* A20 fast gate. */
    inb $0x92, %al
    orb $0x02, %al
    outb %al, $0x92

    /* Load the temporary GDT for the 16->32->64 transition. */
    .byte 0x66
    lgdt s3_gdt_ptr

    movl %cr0, %eax
    orl $0x00000001, %eax
    movl %eax, %cr0

    ljmpl $0x08, $s3_pm32
.size s3_start, . - s3_start

.code32
s3_pm32:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    /* Breadcrumb: reached 32-bit protected mode. */
    orl $0x00000002, 0xA0BC

    /* CR4: PAE | OSFXSR | OSXMMEXCPT (same as AP). */
    movl %cr4, %eax
    orl $0x00000620, %eax
    movl %eax, %cr4

    /* EFER: LME | NXE. */
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x00000900, %eax
    wrmsr

    /* Load saved CR3. */
    movl 0xA000, %eax
    movl %eax, %cr3

    /* CR0: PG | PE | NE. */
    movl %cr0, %eax
    orl $0x80000021, %eax
    movl %eax, %cr0

    ljmpl $0x18, $s3_lm64

.code64
s3_lm64:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs

    /* Breadcrumb: reached 64-bit long mode. */
    movabs $0xA0BC, %r11
    orl $0x00000004, (%r11)

    movabs $0xA000, %r11          /* r11 = &ctx (packed) */

    /* Restore CR4. */
    movq 0x58(%r11), %rax
    movq %rax, %cr4

    /* Restore CR0. */
    movq 0x50(%r11), %rax
    movq %rax, %cr0

    /* Reload saved CR3. */
    movq 0x00(%r11), %rax
    movq %rax, %cr3

    /* Restore GDT and IDT (packed: limit at +0, base at +2). */
    lgdt 0x60(%r11)
    lidt 0x6A(%r11)

    /* Restore data segments. */
    movzwl 0x76(%r11), %eax       /* ds */
    movw %ax, %ds
    movzwl 0x78(%r11), %eax       /* es */
    movw %ax, %es
    movzwl 0x7A(%r11), %eax       /* ss */
    movw %ax, %ss
    movzwl 0x7C(%r11), %eax       /* fs */
    movw %ax, %fs
    movzwl 0x7E(%r11), %eax       /* gs */
    movw %ax, %gs

    /*
     * Reload TR. After S3 the CPU has no task register, and the TSS
     * descriptor in RAM kept its busy bit: clear it before ltr or the load
     * faults with #GP. GDT_TSS is 0x28 (gdt.c).
     */
    movq 0x62(%r11), %rax         /* saved GDT base */
    andb $0xFD, 0x2D(%rax)        /* clear busy bit in TSS type byte */
    movw $0x0028, %ax
    ltr %ax

    /* Restore MSRs. */
    movq 0x80(%r11), %rax         /* EFER */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000080, %ecx
    wrmsr

    movq 0x88(%r11), %rax         /* STAR */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000081, %ecx
    wrmsr

    movq 0x90(%r11), %rax         /* LSTAR */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000082, %ecx
    wrmsr

    movq 0x98(%r11), %rax         /* SFMASK */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000084, %ecx
    wrmsr

    movq 0xA0(%r11), %rax         /* FS_BASE */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000100, %ecx
    wrmsr

    movq 0xA8(%r11), %rax         /* GS_BASE */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000101, %ecx
    wrmsr

    movq 0xB0(%r11), %rax         /* KERNEL_GS_BASE */
    movq %rax, %rdx
    shrq $32, %rdx
    movl $0xC0000102, %ecx
    wrmsr

    /* Restore callee-saved regs. */
    movq 0x20(%r11), %rbx
    movq 0x18(%r11), %rbp
    movq 0x28(%r11), %r12
    movq 0x30(%r11), %r13
    movq 0x38(%r11), %r14
    movq 0x40(%r11), %r15

    /* Restore RSP. */
    movq 0x08(%r11), %rsp

    /* Breadcrumb: about to jump to saved RIP (RFLAGS restored by iretq). */
    movabs $0xA0BC, %r11
    orl $0x00000008, (%r11)

    /*
     * iretq to restore CS:RIP:RFLAGS:RSP:SS with RAX=1. Return with IF
     * clear: the interrupt controllers are not reinitialized until
     * k_port_suspend_restore(), so a timer interrupt here would fault on
     * stale hardware state.
     */
    movabs $0xA000, %r11
    movzwq 0x7A(%r11), %rcx       /* saved SS */
    movq 0x08(%r11), %rdx         /* saved RSP */
    movq 0x48(%r11), %rsi         /* saved RFLAGS */
    andq $-513, %rsi              /* clear IF */
    movzwq 0x74(%r11), %rdi       /* saved CS */
    movq 0x10(%r11), %r8          /* saved RIP */
    pushq %rcx                    /* SS */
    pushq %rdx                    /* RSP */
    pushq %rsi                    /* RFLAGS */
    pushq %rdi                    /* CS */
    pushq %r8                     /* RIP */
    movl $1, %eax
    iretq

1:
    cli
    hlt
    jmp 1b

/*
 * Temporary GDT for the transition, same shape as AP trampoline.
 * Linked at 0x9000, so gdt is at 0x9E00, ptr at 0x9DF0.
 */
. = 0x0DF0
s3_gdt_ptr:
    .word 0x0027
    .long 0x00009E00

. = 0x0E00
s3_gdt:
    .quad 0x0000000000000000
    .quad 0x00CF9A000000FFFF /* 32-bit code */
    .quad 0x00CF92000000FFFF /* 32-bit data */
    .quad 0x00AF9A000000FFFF /* 64-bit code */
    .quad 0x00CF92000000FFFF /* data */

.section .note.GNU-stack, "", @progbits
