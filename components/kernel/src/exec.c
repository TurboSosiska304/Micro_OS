/*
 * The format of a program is checked here and nowhere else: the loader of the
 * syscall layer takes the bytes of a file, asks this file whether they are an
 * image, and then asks the port to run it. Keeping the two apart means the
 * parser can be tested on a machine that cannot execute a program at all.
 */
#include "kernel/exec.h"

#include "kernel/config.h"
#include "kernel/errno.h"
#include "kernel/log.h"
#include "kernel/port.h"
#include "kernel/task.h"

#if KERNEL_EXEC

/* A flag this generation does not know may change the meaning of the image. */
#define K_EXEC_FLAGS_NONE 0u

/*
 * The environment of a program that was given none. The names are the ones
 * every program of a Unix-like machine looks for, and the values are the
 * facts of this system: there is one user, its home is the root, and the
 * programs live in /bin. It is a table of the kernel and not something the
 * shell builds yet, because the shell has no `export` (see docs/debts.md).
 */
static const char *const g_exec_environ[] = {
    "PATH=/bin", "HOME=/", "USER=root", "PWD=/", NULL,
};

const char *const *k_exec_environ(void)
{
    return g_exec_environ;
}

/*
 * The header is read byte by byte and not through a struct: the bytes of a
 * file have no alignment in memory, and a cast to a k_u32_t pointer would be
 * a fault on a machine that does not forgive it (or a quiet byte swap on a
 * big-endian one).
 */
static k_u32_t exec_read_u32(const void *data, k_size_t offset)
{
    const k_u8_t *bytes = (const k_u8_t *)data + offset;

    return (k_u32_t)bytes[0] | ((k_u32_t)bytes[1] << 8) | ((k_u32_t)bytes[2] << 16) |
           ((k_u32_t)bytes[3] << 24);
}

int k_exec_image_check(k_size_t size)
{
    if (size < K_EXEC_HEADER_SIZE) {
        return KERR_INVAL;
    }

    if (size > (k_size_t)K_EXEC_MAX_IMAGE) {
        return KERR_TOOBIG;
    }

    return 0;
}

static int exec_parse_mox1(const void *data, k_size_t size, struct k_exec_image *out)
{
    k_u32_t magic;
    k_u32_t version;
    k_u32_t flags;
    k_u32_t arch;
    k_u32_t entry;
    k_u32_t text_size;
    k_u32_t data_size;
    k_u32_t bss_size;
    k_u64_t end;
    k_u64_t entry_limit;

    magic = exec_read_u32(data, 0);
    version = exec_read_u32(data, 4);
    flags = exec_read_u32(data, 8);
    entry = exec_read_u32(data, 12);
    text_size = exec_read_u32(data, 16);
    data_size = exec_read_u32(data, 20);
    bss_size = exec_read_u32(data, 24);
    arch = exec_read_u32(data, 28);

    if (magic != K_EXEC_MAGIC) {
        return -1;
    }

    if (version != K_EXEC_VERSION) {
        kwarn("exec: the image is version %u, this kernel reads version %u", (unsigned)version,
              (unsigned)K_EXEC_VERSION);
        return -1;
    }

    if ((flags & K_EXEC_FLAG_WX) != 0u) {
        kwarn("exec: the image asks for a page both writable and executable");
        return -1;
    }

    if ((flags & ~K_EXEC_FLAGS_KNOWN) != 0u) {
        return -1;
    }

    if (arch != K_EXEC_ARCH_X86_64 && arch != K_EXEC_ARCH_XTENSA) {
        return -1;
    }

    if (text_size == 0 || (text_size & 3u) != 0 || (data_size & 3u) != 0 || (bss_size & 3u) != 0) {
        return -1;
    }

    if (bss_size > K_EXEC_BSS_MAX) {
        return -1;
    }

    end = (k_u64_t)K_EXEC_HEADER_SIZE + text_size + data_size;
    if (end > (k_u64_t)size) {
        return -1;
    }

    entry_limit = (k_u64_t)K_EXEC_HEADER_SIZE + text_size;
    if ((k_u64_t)entry < K_EXEC_HEADER_SIZE || (k_u64_t)entry >= entry_limit) {
        return -1;
    }

    out->data = data;
    out->size = size;
    out->path = NULL;
    out->arch = arch;
    out->setuid = (flags & K_EXEC_FLAG_SETUID) != 0u;
    out->entry = (k_size_t)entry;
    out->text_size = (k_size_t)text_size;
    out->data_size = (k_size_t)data_size;
    out->bss_size = (k_size_t)bss_size;
    out->envp = NULL;
    out->magic = magic;
    out->version = version;
    out->flags = flags;
    out->abi = 0;
    out->text_vaddr = 0;
    out->data_vaddr = 0;
    out->export_off = 0;
    out->export_cnt = 0;
    out->reloc_off = 0;
    out->reloc_cnt = 0;
    out->strtab_off = 0;
    out->strtab_size = 0;
    out->image_base = 0;
    out->data_file_off = 0;

    return 0;
}

static int exec_parse_mox2(const void *data, k_size_t size, struct k_exec_image *out)
{
    k_u32_t magic;
    k_u32_t version;
    k_u32_t abi;
    k_u32_t flags;
    k_u32_t entry;
    k_u32_t text_size;
    k_u32_t data_size;
    k_u32_t bss_size;
    k_u32_t arch;
    k_u32_t text_vaddr;
    k_u32_t data_vaddr;
    k_u32_t export_off;
    k_u32_t export_cnt;
    k_u32_t reloc_off;
    k_u32_t reloc_cnt;
    k_u32_t strtab_off;
    k_u32_t strtab_size;
    k_u32_t image_base;
    k_u32_t data_file_off;
    k_u64_t end;
    k_u64_t entry_limit;
    k_u64_t tail_end;

    if (size < K_EXEC_V2_HEADER_SIZE) {
        return -1;
    }

    magic = exec_read_u32(data, 0);
    version = exec_read_u32(data, 4);
    abi = exec_read_u32(data, 8);
    flags = exec_read_u32(data, 12);
    entry = exec_read_u32(data, 16);
    text_size = exec_read_u32(data, 20);
    data_size = exec_read_u32(data, 24);
    bss_size = exec_read_u32(data, 28);
    arch = exec_read_u32(data, 32);
    text_vaddr = exec_read_u32(data, 36);
    data_vaddr = exec_read_u32(data, 40);
    export_off = exec_read_u32(data, 44);
    export_cnt = exec_read_u32(data, 48);
    reloc_off = exec_read_u32(data, 52);
    reloc_cnt = exec_read_u32(data, 56);
    strtab_off = exec_read_u32(data, 60);
    strtab_size = exec_read_u32(data, 64);
    image_base = exec_read_u32(data, 68);
    data_file_off = exec_read_u32(data, 72);

    if (magic != K_EXEC_MAGIC_V2) {
        return -1;
    }

    if (version != K_EXEC_VERSION) {
        kwarn("exec: the MOX2 image is version %u, this kernel reads version %u", (unsigned)version,
              (unsigned)K_EXEC_VERSION);
        return -1;
    }

    if ((flags & K_EXEC_FLAG_WX) != 0u) {
        kwarn("exec: the image asks for a page both writable and executable");
        return -1;
    }

    if ((flags & ~K_EXEC_V2_FLAGS_KNOWN) != 0u) {
        return -1;
    }

    if (arch != K_EXEC_ARCH_X86_64 && arch != K_EXEC_ARCH_XTENSA) {
        return -1;
    }

    /* Text/data must be 16-byte padded per P1; bss multiple of 4. */
    if (text_size == 0 || (text_size & 15u) != 0 || (data_size & 15u) != 0 ||
        (bss_size & 3u) != 0) {
        return -1;
    }

    if (bss_size > K_EXEC_BSS_MAX) {
        return -1;
    }

    end = (k_u64_t)data_file_off + data_size;
    if (data_file_off < K_EXEC_V2_HEADER_SIZE ||
        data_file_off < (k_u64_t)K_EXEC_V2_HEADER_SIZE + text_size) {
        return -1;
    }
    if (end > (k_u64_t)size) {
        return -1;
    }

    entry_limit = (k_u64_t)K_EXEC_V2_HEADER_SIZE + text_size;
    if ((flags & K_EXEC_FLAG_LIB) == 0u) {
        if ((k_u64_t)entry < K_EXEC_V2_HEADER_SIZE || (k_u64_t)entry >= entry_limit) {
            return -1;
        }
    }

    /* Validate table bounds. */
    tail_end = end;
    if (export_cnt > 0) {
        k_u64_t eend = (k_u64_t)export_off + 16u + (k_u64_t)export_cnt * 20u;
        if (export_off < end || eend > (k_u64_t)size || eend < export_off) {
            return -1;
        }
        if (eend > tail_end) {
            tail_end = eend;
        }
    }
    if (reloc_cnt > 0) {
        k_u64_t rend = (k_u64_t)reloc_off + (k_u64_t)reloc_cnt * 16u;
        if (reloc_off < end || rend > (k_u64_t)size || rend < reloc_off) {
            return -1;
        }
        if (rend > tail_end) {
            tail_end = rend;
        }
    }
    if (strtab_size > 0) {
        k_u64_t send = (k_u64_t)strtab_off + strtab_size;
        if (strtab_off < end || send > (k_u64_t)size || send < strtab_off) {
            return -1;
        }
        if (send > tail_end) {
            tail_end = send;
        }
    }

    (void)tail_end;

    out->data = data;
    out->size = size;
    out->path = NULL;
    out->arch = arch;
    out->setuid = (flags & K_EXEC_FLAG_SETUID) != 0u;
    out->entry = (k_size_t)entry;
    out->text_size = (k_size_t)text_size;
    out->data_size = (k_size_t)data_size;
    out->bss_size = (k_size_t)bss_size;
    out->envp = NULL;
    out->magic = magic;
    out->version = version;
    out->flags = flags;
    out->abi = abi;
    out->text_vaddr = text_vaddr;
    out->data_vaddr = data_vaddr;
    out->export_off = export_off;
    out->export_cnt = export_cnt;
    out->reloc_off = reloc_off;
    out->reloc_cnt = reloc_cnt;
    out->strtab_off = strtab_off;
    out->strtab_size = strtab_size;
    out->image_base = image_base;
    out->data_file_off = data_file_off;

    return 0;
}

int k_exec_parse(const void *data, k_size_t size, struct k_exec_image *out)
{
    k_u32_t magic;

    if (data == NULL || out == NULL || size < K_EXEC_HEADER_SIZE) {
        return -1;
    }

    magic = exec_read_u32(data, 0);
    if (magic == K_EXEC_MAGIC) {
        return exec_parse_mox1(data, size, out);
    }
    if (magic == K_EXEC_MAGIC_V2) {
        return exec_parse_mox2(data, size, out);
    }

    return -1;
}

int k_exec_parse_header(const void *header, k_size_t size, struct k_exec_image *out)
{
    /* MOX1 needs 32 bytes, MOX2 needs 80. The caller gives at least the
     * larger of the two when reading a file. */
    return k_exec_parse(header, size, out);
}

/*
 * The status of the program that ran last, in the range every system of
 * processes uses: eight bits. It is a variable of the kernel and not a return
 * value carried through the stack of the port, because the port returns to
 * its own caller with the shape of its own contract (0 is "the program ran
 * and came back") and the number is a fact about the program, not about the
 * machine.
 */
static int g_exec_exit_code;

void k_exec_exit(int code)
{
    /*
     * A program is code the kernel did not write, and the register it leaves
     * behind is wider than a status: the low byte is the code, as the status
     * of a process on every system that has one. A value of -1 then reads as
     * 255 and not as a refusal of the machine, which is what makes the answer
     * of execve unambiguous.
     */
    g_exec_exit_code = code & 0xFF;
}

int k_exec_run(const struct k_exec_image *image, char *const argv[])
{
    struct k_exec_image run;
    void *base;
    k_u64_t entry_limit;
    k_u64_t start;
    k_u64_t end;
    int port_arch;
    int rc;

    if (image == NULL || image->text_size == 0) {
        return K_EXEC_RUN_REFUSED;
    }

    /* The bytes are either in the memory of the caller or in a file the port
     * maps; neither is a machine without a program. */
    if (image->data == NULL && image->path == NULL) {
        return K_EXEC_RUN_REFUSED;
    }

    /*
     * The image names the machine its bytes are code for, and the port names
     * the machine it is. The two are compared before the machine is asked
     * whether it can run anything at all: a file of another machine is not a
     * program of this one whatever this one is able to do, and the answer is
     * ENOEXEC at the edge rather than ENOSYS. A port with no machine to name
     * (-1) has nothing to compare; its answer is the NO_MACHINE below.
     */
    port_arch = k_port_exec_arch();
    if (port_arch >= 0 && (k_u32_t)port_arch != image->arch) {
        return K_EXEC_RUN_OTHER_ARCH;
    }

    /*
     * A machine that cannot run a program says so before anything is checked
     * against its memory: the answer is the same for every image, and -2 is
     * the word the syscall layer turns into ENOSYS.
     */
    if (!k_port_exec_supported()) {
        return K_EXEC_RUN_NO_MACHINE;
    }

    base = k_port_exec_base();
    if (base == NULL) {
        return K_EXEC_RUN_NO_MACHINE;
    }

    /*
     * The image has to fit the window of the port. The entry has already been
     * checked by the parse, but the call may be given a structure that was not
     * parsed, so the two facts that keep the copy and the clear inside the
     * window are checked again.
     */
    entry_limit = (k_u64_t)K_EXEC_HEADER_SIZE + image->text_size;
    if ((k_u64_t)image->entry < K_EXEC_HEADER_SIZE || (k_u64_t)image->entry >= entry_limit) {
        return K_EXEC_RUN_REFUSED;
    }

    if (image->bss_size > K_EXEC_BSS_MAX) {
        return K_EXEC_RUN_REFUSED;
    }

    start = (k_u64_t)(uintptr_t)base;
    end = start + (k_u64_t)image->text_size + image->data_size + image->bss_size;

    /* A window at the zero page is not a window, and a wrapped sum is not a fit. */
    if (start == 0 || end <= start) {
        return K_EXEC_RUN_REFUSED;
    }

    /*
     * A program that never returns never gets here. A program that returns
     * ends the call with the status the port reported (k_exec_exit, 0 when it
     * reported nothing), and a port that refuses the image answers REFUSED.
     *
     * The status is cleared first: a port that comes back without reporting
     * one must not hand out the code of the program that ran before it.
     *
     * A program started without a vector of its own gets the environment of
     * the system, so that the entry of every program is the same shape and a
     * program does not have to ask whether envp is NULL. The copy is local:
     * the structure of the caller is not written to.
     */
    if (image->envp == NULL) {
        run = *image;
        run.envp = k_exec_environ();
        image = &run;
    }

    g_exec_exit_code = 0;
    rc = k_port_exec_enter(image, argv);

    /*
     * The image replaced the caller of the call: the port has made it the
     * memory and the entry of the same task, and the return of the system
     * call is the entry of the new program. The answer travels as it is, so
     * that kernel/ksys.c can end the call with 0 and let the frame do the
     * rest; a status and the refusal below are for the other shape.
     */
    if (rc == K_EXEC_RUN_REPLACED) {
        return K_EXEC_RUN_REPLACED;
    }

    {
        int status = (rc == 0) ? g_exec_exit_code : K_EXEC_RUN_REFUSED;
        struct task *caller = task_self();

        if (status >= 0 && caller != NULL) {
            caller->exec_status = status;
        }
        return status;
    }
}

#endif /* KERNEL_EXEC */
