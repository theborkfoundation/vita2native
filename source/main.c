#include "cli.h"
#include "config.h"

#include <limits.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <signal.h>
#include <time.h>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include "fs.h"
#include "gfx.h"
#include "host.h"
#include "jit.h"
#include "load.h"
#include "log.h"
#include "module.h"
#include "netlog.h"
#include "overlay.h"
#include "settings.h"
#include "version.h"
#include "vpk.h"

#include "modules/SceCtrl.h"
#include "modules/SceAudio.h"
#include "modules/SceAudiodec.h"
#include "modules/SceFios2.h"
#include "modules/SceAtrac.h"
#include "modules/SceDisplay.h"
#include "modules/SceGxm.h"
#include "modules/SceKernelThreadMgr.h"
#include "modules/SceLibKernel.h"
#include "modules/SceModulemgr.h"
#include "modules/SceProcessmgr.h"
#include "modules/SceSqlite.h"
#include "modules/SceSysmem.h"
#include "modules/SceTouch.h"

#if defined(__arm__)
/*
 * Call-target tracing.
 *
 * Vita binaries - Unity in particular - reach their allocator through
 * `movw ip,#lo / movt ip,#hi / ... / blx ip`, so a call site has no
 * PC-relative branch to retarget, and the callee can be more than 16 MiB away
 * from any scratch space after the image (the 32-bit Thumb `bl` range).
 *
 * The pairs hold absolute addresses, so every call site can be repointed at
 * one shared stub placed after the image. The stub records the arguments,
 * calls the original function with a return trampoline as its link register,
 * and the trampoline records the result before resuming the guest.
 *
 * VITA2NATIVE_DEBUG_TRACE_TARGET=<vita address>[,<address>...]
 */
#define TRACE_RING_SIZE 32
#define TRACE_STACK_SIZE 16

typedef struct {
    uint32_t tag;
    uint32_t r0, r1, r2, r3;
    uint32_t a5, a6;
    uint32_t lr;
    uint32_t result;
} TraceCall;

static TraceCall g_trace_ring[TRACE_RING_SIZE];
static unsigned g_trace_count;

static __thread TraceCall t_trace_pending[TRACE_STACK_SIZE];
static __thread unsigned t_trace_depth;

static void __attribute__((noinline)) trace_call_enter(const uint32_t *frame, uint32_t tag)
{
    TraceCall *call;

    if (t_trace_depth >= TRACE_STACK_SIZE)
        return;

    call = &t_trace_pending[t_trace_depth++];
    call->tag = tag;
    call->r0 = frame[0];
    call->r1 = frame[1];
    call->r2 = frame[2];
    call->r3 = frame[3];
    call->a5 = frame[6];
    call->a6 = frame[7];
    call->lr = frame[5];
    call->result = 0;
}

/* Returns the address the traced function has to return to. */
static uint32_t __attribute__((noinline)) trace_call_leave(const uint32_t *frame)
{
    TraceCall *action;
    uint32_t result = frame[0];

    if (t_trace_depth == 0)
        return 0;

    action = &t_trace_pending[--t_trace_depth];
    action->result = result;
    g_trace_ring[g_trace_count++ % TRACE_RING_SIZE] = *action;

    return action->lr;
}

static void trace_dump_ring(void)
{
    char line[224];
    unsigned count = g_trace_count < TRACE_RING_SIZE ? g_trace_count : TRACE_RING_SIZE;
    unsigned start = g_trace_count - count;

    for (unsigned i = 0; i < count; i++) {
        const TraceCall *call = &g_trace_ring[(start + i) % TRACE_RING_SIZE];
        int length = snprintf(line, sizeof(line),
                              "vita2native: trace image+0x%06" PRIx32
                              ": r0=%08" PRIx32 " r1=%08" PRIx32 " r2=%08" PRIx32
                              " r3=%08" PRIx32 " a5=%08" PRIx32 " a6=%08" PRIx32
                              " lr=%08" PRIx32 " -> %08" PRIx32 "\n",
                              call->tag, call->r0, call->r1, call->r2, call->r3, call->a5,
                              call->a6, call->lr, call->result);

        if (length > 0)
            write(STDERR_FILENO, line, (size_t)length);
    }
}

static uint16_t trace_read_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void write_thumb_movw(uint8_t *p, unsigned reg, uint16_t imm)
{
    uint16_t upper = (uint16_t)(0xF240 | (((imm >> 11) & 1) << 10) | ((imm >> 12) & 0xF));
    uint16_t lower =
        (uint16_t)((((imm >> 8) & 7) << 12) | ((reg & 0xF) << 8) | (imm & 0xFF));

    memcpy(p, &upper, 2);
    memcpy(p + 2, &lower, 2);
}

static void write_thumb_movt(uint8_t *p, unsigned reg, uint16_t imm)
{
    uint16_t upper = (uint16_t)(0xF2C0 | (((imm >> 11) & 1) << 10) | ((imm >> 12) & 0xF));
    uint16_t lower =
        (uint16_t)((((imm >> 8) & 7) << 12) | ((reg & 0xF) << 8) | (imm & 0xFF));

    memcpy(p, &upper, 2);
    memcpy(p + 2, &lower, 2);
}

static uint32_t thumb_mov_imm(uint16_t upper, uint16_t lower)
{
    return ((uint32_t)(upper & 0xF) << 12) | (((upper >> 10) & 1) << 11) |
           (((lower >> 12) & 7) << 8) | (lower & 0xFF);
}

/* Extent of the executable segments inside the JIT mapping. */
static size_t image_code_end(const LoadedModuleInfo *info, uintptr_t rx)
{
    size_t end = 0;

    for (int i = 0; i < info->num_segments; i++) {
        const LoadedSegment *segment = &info->segments[i];
        size_t segment_end;

        if (!(segment->perms & 1))
            continue;

        segment_end = ((uintptr_t)segment->vaddr - rx) + segment->memsz;
        if (segment_end > end)
            end = segment_end;
    }

    return end;
}

static const LoadedSegment *find_code_segment(const LoadedModuleInfo *info, uint32_t address,
                                              uint32_t *offset)
{
    for (int i = 0; i < info->num_segments; i++) {
        const LoadedSegment *segment = &info->segments[i];

        if (!(segment->perms & 1))
            continue;

        if (address >= segment->vita_vaddr && address - segment->vita_vaddr < segment->memsz) {
            *offset = address - segment->vita_vaddr;
            return segment;
        }
    }

    return NULL;
}

/*
 * The probe frame is {r0-r3, r12, lr} followed by the caller's stack
 * arguments, so frame[6] is the fifth argument.
 *
 * Layout: [0] entry stub (48 bytes), [48] return trampoline (28 bytes).
 */
#define TRACE_STUB_SIZE 80

static void write_call_probe_stub(uint8_t *stub, uintptr_t stub_rx, uintptr_t target,
                                  uint32_t tag)
{
    /* The host build may be ARM or Thumb; let the function pointer's bit pick. */
    const uintptr_t enter = (uintptr_t)&trace_call_enter;
    const uintptr_t leave = (uintptr_t)&trace_call_leave;
    const uint32_t trampoline_addr = (uint32_t)(stub_rx + 48) | 1;
    const uint16_t push_frame[] = {0xE92D, 0x500F}; /* push.w {r0-r3, r12, lr} */
    const uint16_t pop_frame[] = {0xE8BD, 0x500F};  /* pop.w {r0-r3, r12, lr} */
    const uint16_t mov_r0_sp = 0x4668;              /* mov r0, sp */
    const uint16_t blx_r12 = 0x47E0;                /* blx r12 */
    const uint16_t bx_r12 = 0x4760;                 /* bx r12 */
    const uint16_t bx_lr = 0x4770;                  /* bx lr */
    const uint16_t str_r0_sp = 0x9005;              /* str r0, [sp, #20] */
    const uint16_t nop = 0xBF00;

    memcpy(stub, push_frame, sizeof(push_frame));
    memcpy(stub + 4, &mov_r0_sp, 2);
    write_thumb_movw(stub + 6, 1, (uint16_t)tag);
    write_thumb_movt(stub + 10, 1, (uint16_t)(tag >> 16));
    write_thumb_movw(stub + 14, 12, (uint16_t)enter);
    write_thumb_movt(stub + 18, 12, (uint16_t)(enter >> 16));
    memcpy(stub + 22, &blx_r12, 2);
    memcpy(stub + 24, pop_frame, sizeof(pop_frame));
    write_thumb_movw(stub + 28, 12, (uint16_t)target);
    write_thumb_movt(stub + 32, 12, (uint16_t)(target >> 16));
    write_thumb_movw(stub + 36, 14, (uint16_t)trampoline_addr);
    write_thumb_movt(stub + 40, 14, (uint16_t)(trampoline_addr >> 16));
    memcpy(stub + 44, &bx_r12, 2);

    memcpy(stub + 48, push_frame, sizeof(push_frame));
    memcpy(stub + 52, &mov_r0_sp, 2);
    write_thumb_movw(stub + 54, 12, (uint16_t)leave);
    write_thumb_movt(stub + 58, 12, (uint16_t)(leave >> 16));
    memcpy(stub + 62, &blx_r12, 2);
    memcpy(stub + 64, &str_r0_sp, 2);
    memcpy(stub + 66, pop_frame, sizeof(pop_frame));
    memcpy(stub + 70, &bx_lr, 2);
    memcpy(stub + 72, &nop, 2);
    memcpy(stub + 74, &nop, 2);
}

/* Repoints every `movw/movt ip` pair that builds `address` at `stub`. */
static unsigned trace_repoint(const LoadedModuleInfo *info, uintptr_t stub, uint32_t address,
                              uint32_t tag)
{
    uintptr_t rx = (uintptr_t)info->code_rx;
    uintptr_t rw = (uintptr_t)info->code_rw;
    unsigned patched = 0;

    for (int i = 0; i < info->num_segments; i++) {
        const LoadedSegment *segment = &info->segments[i];
        uint8_t *base;
        size_t off;

        if (!(segment->perms & 1))
            continue;

        base = (uint8_t *)rw + ((uintptr_t)segment->vaddr - rx);

        for (off = 0; off + 8 <= segment->memsz; off += 2) {
            uint16_t upper = trace_read_u16(base + off);
            uint16_t lower;
            size_t next;
            bool found = false;
            uint32_t value;

            if ((upper & 0xFBF0) != 0xF240)
                continue;

            lower = trace_read_u16(base + off + 2);
            if (lower & 0x8000)
                continue; /* not a MOVW */

            /* The matching MOVT can be separated by a few instructions. */
            for (next = off + 4; next + 4 <= segment->memsz && next <= off + 24; next += 2) {
                uint16_t next_upper = trace_read_u16(base + next);
                uint16_t next_lower = trace_read_u16(base + next + 2);

                if ((next_upper & 0xFBF0) != 0xF2C0)
                    continue;
                if (((next_lower >> 8) & 0xF) != ((lower >> 8) & 0xF))
                    continue;

                found = true;
                break;
            }

            if (!found)
                continue;

            value = thumb_mov_imm(upper, lower) |
                    (thumb_mov_imm(trace_read_u16(base + next),
                                   trace_read_u16(base + next + 2)) << 16);

            /* The instructions have already been relocated to host addresses. */
            if (value != address && value != (address | 1))
                continue;

            write_thumb_movw(base + off, 12, (uint16_t)stub);
            write_thumb_movt(base + next, 12, (uint16_t)(stub >> 16));
            patched++;
        }
    }

    if (patched)
        LOG("Trace: repointed %u call(s) to image+0x%06" PRIx32, patched, tag);

    return patched;
}

static void install_target_trace(const LoadedModuleInfo *info, size_t image_size,
                                 uint32_t target, size_t *stub_cursor)
{
    uintptr_t rx = (uintptr_t)info->code_rx;
    uintptr_t rw = (uintptr_t)info->code_rw;
    size_t stub_offset = (*stub_cursor + 3) & ~(size_t)3;
    const LoadedSegment *segment;
    uint32_t offset = 0;
    uint32_t host_target;

    segment = find_code_segment(info, target, &offset);
    if (!segment) {
        LOG("Trace: 0x%08" PRIx32 " is not inside an executable segment", target);
        return;
    }

    if (!rx || !rw || stub_offset + TRACE_STUB_SIZE > image_size) {
        LOG("Trace: no room for a stub (offset 0x%zx, image 0x%zx)", stub_offset, image_size);
        return;
    }

    host_target = (uint32_t)((uintptr_t)segment->vaddr + offset);
    write_call_probe_stub((uint8_t *)rw + stub_offset, rx + stub_offset, host_target, offset);

    if (trace_repoint(info, (uintptr_t)rx + stub_offset + 1, host_target, offset))
        *stub_cursor = stub_offset + TRACE_STUB_SIZE;
}
#endif

/* Base of the main executable's image, for crash-time diagnostics. */
static uintptr_t g_main_image_rw;
static size_t g_main_image_size;

#if defined(__arm__)
#include <signal.h>
#include <execinfo.h>
#include <sys/auxv.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef HWCAP_NEON
#define HWCAP_NEON (1UL << 12)
#endif

static void check_host_cpu(void)
{
    if (!(getauxval(AT_HWCAP) & HWCAP_NEON))
        fatal_error("This CPU does not support NEON.",
                    "A 32-bit ARMv7-A CPU with NEON is required to run Vita code.");
}

/* Prints the mappings around the faulting address; the guest runs inside a
   host process, so this is the only reliable way to tell which module or
   allocation the fault belongs to. */
static void dump_maps_around(unsigned long address)
{
    static const char header[] = "vita2native: mappings around the fault:\n";
    char line[512];
    int printed = 0;
    FILE *maps = fopen("/proc/self/maps", "r");

    (void)address;

    if (!maps)
        return;

    write(STDERR_FILENO, header, sizeof(header) - 1);
    while (fgets(line, sizeof(line), maps)) {
        if (printed++ > 400)
            break;
        write(STDERR_FILENO, line, strlen(line));
    }

    fclose(maps);
}

static bool read_guest_u32(unsigned long address, uint32_t *out)
{
    struct iovec local = { out, sizeof(*out) };
    struct iovec remote = { (void *)address, sizeof(*out) };

    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)sizeof(*out);
}

static void dump_guest_words(unsigned long address, int count)
{
    uint32_t words[64];
    char message[1024];
    struct iovec local;
    struct iovec remote;
    int length;

    if (count > (int)ARRAY_SIZE(words))
        count = (int)ARRAY_SIZE(words);

    local.iov_base = words;
    local.iov_len = sizeof(uint32_t) * (size_t)count;
    remote.iov_base = (void *)address;
    remote.iov_len = local.iov_len;

    if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != (ssize_t)local.iov_len)
        return;

    length = snprintf(message, sizeof(message), "vita2native: [0x%08lx]", address);
    for (int i = 0; i < count && length > 0 && length < (int)sizeof(message) - 16; i++)
        length += snprintf(message + length, sizeof(message) - (size_t)length, " %08" PRIx32,
                           words[i]);
    if (length > 0) {
        message[length++] = '\n';
        write(STDERR_FILENO, message, (size_t)length);
    }
}

/* Anonymous read/write mappings of at least 1 MiB, with their first words.
   Used to tell host-allocated arenas from guest ones when tracking down heap
   problems. */
static void dump_big_anon_mappings(const char *tag)
{
    char line[512];
    FILE *maps = fopen("/proc/self/maps", "r");

    if (!maps)
        return;

    while (fgets(line, sizeof(line), maps)) {
        unsigned long lo, hi;
        char message[160];
        int length;

        if (sscanf(line, "%lx-%lx", &lo, &hi) != 2)
            continue;
        if (hi - lo < 0x100000)
            continue;
        if (!strstr(line, "rw-p 00000000 00:00 0"))
            continue;

        length = snprintf(message, sizeof(message),
                          "vita2native: %s anon %08lx-%08lx (0x%lx)\n", tag, lo, hi, hi - lo);
        if (length > 0)
            write(STDERR_FILENO, message, (size_t)length);
        dump_guest_words(lo, 8);
    }

    fclose(maps);
}

static void dump_guest_bytes(const char *path, unsigned long address, size_t length)
{
    struct iovec local;
    struct iovec remote;
    uint8_t *buffer;
    FILE *file;

    buffer = malloc(length);
    if (!buffer)
        return;

    local.iov_base = buffer;
    local.iov_len = length;
    remote.iov_base = (void *)address;
    remote.iov_len = length;

    if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != (ssize_t)length) {
        free(buffer);
        return;
    }

    file = fopen(path, "wb");
    if (file) {
        fwrite(buffer, 1, length, file);
        fclose(file);
    }

    free(buffer);
}

/*
 * A signal carries no frame chain, and the interesting frames are guest ones.
 * Scan the faulting stack for words that point into an executable mapping and
 * print them, so a crash report names the callers instead of only the faulting
 * instruction. Bounded and allocation-free: it runs inside the signal handler.
 */
#define CRASH_STACK_WORDS 0x300
#define CRASH_STACK_RANGES 64
#define CRASH_STACK_SHOWN 24

typedef struct {
    unsigned long lo;
    unsigned long hi;
    bool executable;
} CrashMapRange;

static int crash_read_ranges(CrashMapRange *ranges, int max)
{
    char line[512];
    FILE *maps = fopen("/proc/self/maps", "r");
    int count = 0;

    if (!maps)
        return 0;

    while (count < max && fgets(line, sizeof(line), maps)) {
        unsigned long lo, hi;
        char perms[8];

        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) == 3) {
            ranges[count].lo = lo;
            ranges[count].hi = hi;
            ranges[count].executable = perms[2] == 'x';
            count++;
        }
    }

    fclose(maps);
    return count;
}

static bool crash_range_executable(const CrashMapRange *ranges, int count, unsigned long address)
{
    for (int i = 0; i < count; i++) {
        if (address >= ranges[i].lo && address < ranges[i].hi)
            return ranges[i].executable;
    }

    return false;
}

static void crash_dump_code_page(const char *prefix, unsigned long address)
{
    unsigned long page = address & ~0xffful;
    char path[PATH_MAX];
    uint8_t bytes[0x1000];
    struct iovec local = { bytes, sizeof(bytes) };
    struct iovec remote = { (void *)page, sizeof(bytes) };
    FILE *file;
    int length;

    if (!prefix || !*prefix || !page || page < 0x1000)
        return;
    if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != (ssize_t)sizeof(bytes))
        return;

    length = snprintf(path, sizeof(path), "%s.%08lx.bin", prefix, page);
    if (length <= 0 || length >= (int)sizeof(path))
        return;
    file = fopen(path, "wb");
    if (!file)
        return;
    fwrite(bytes, 1, sizeof(bytes), file);
    fclose(file);
}

static void dump_guest_stack(unsigned long sp, const char *code_dump)
{
    unsigned long dumped[4];
    int dumped_count = 0;

    CrashMapRange ranges[CRASH_STACK_RANGES];
    uint32_t words[CRASH_STACK_WORDS / sizeof(uint32_t)];
    struct iovec local = { words, sizeof(words) };
    struct iovec remote = { (void *)sp, sizeof(words) };
    int range_count = crash_read_ranges(ranges, CRASH_STACK_RANGES);
    int shown = 0;
    char message[128];

    if (range_count <= 0 || !sp)
        return;
    if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) <= 0)
        return;

    for (size_t i = 0; i < ARRAY_SIZE(words) && shown < CRASH_STACK_SHOWN; i++) {
        uint32_t value = words[i];
        unsigned long address = (unsigned long)value & ~1ul;
        int length;

        if (!value || !crash_range_executable(ranges, range_count, address))
            continue;

        length = snprintf(message, sizeof(message), "vita2native: stack +0x%03zx -> 0x%08x\n",
                          i * sizeof(uint32_t), value);
        if (length > 0)
            write(STDERR_FILENO, message, (size_t)length);
        shown++;

        /* The first pages of code the stack points into answer "who called
           this" for JIT'ed guest code, which cannot be read from the image. */
        if (code_dump && dumped_count < (int)ARRAY_SIZE(dumped)) {
            unsigned long page = address & ~0xffful;
            bool seen = false;

            for (int d = 0; d < dumped_count; d++)
                seen = seen || dumped[d] == page;
            if (!seen) {
                dumped[dumped_count++] = page;
                crash_dump_code_page(code_dump, address);
            }
        }
    }
}

static unsigned long mapping_start(unsigned long address)
{
    char line[512];
    FILE *maps = fopen("/proc/self/maps", "r");
    unsigned long start = 0;

    if (!maps)
        return 0;

    while (fgets(line, sizeof(line), maps)) {
        unsigned long lo, hi;

        if (sscanf(line, "%lx-%lx", &lo, &hi) == 2 && address >= lo && address < hi) {
            start = lo;
            break;
        }
    }

    fclose(maps);
    return start;
}

static void guest_signal_handler(int signal, siginfo_t *info, void *context)
{
    ucontext_t *uc = context;
    char message[320];
    int length;

    /*
     * A runtime that asked for CPU exceptions (Mono's exception thread) takes
     * the fault: it parks this thread with its context and later redirects it,
     * so the handler must return rather than tear the process down.
     */
    {
        static int handoffs;

        /* The first few hand-offs are worth a stack: the runtime resumes into
           code the guest stack names, and a wrong redirect shows up as a
           caller that has no business being there. */
        if (handoffs < 3 && vita2native_env_flag("VITA2NATIVE_DEBUG_MONO")) {
            handoffs++;
            dump_guest_stack((unsigned long)uc->uc_mcontext.arm_sp, NULL);
        }
    }

    if (SceKernelThreadMgr_deliver_fault(context, signal,
                                         info ? (unsigned long)info->si_addr : 0UL))
        return;

    length = snprintf(message, sizeof(message),
                      "vita2native: guest signal %d at pc=0x%08lx lr=0x%08lx sp=0x%08lx "
                      "fault=0x%08lx\n",
                      signal, (unsigned long)uc->uc_mcontext.arm_pc,
                      (unsigned long)uc->uc_mcontext.arm_lr,
                      (unsigned long)uc->uc_mcontext.arm_sp,
                      info ? (unsigned long)info->si_addr : 0UL);
    if (length > 0)
        write(STDERR_FILENO, message, (size_t)length);

    length = snprintf(message, sizeof(message),
                      "vita2native: r0=%08lx r1=%08lx r2=%08lx r3=%08lx r4=%08lx r5=%08lx "
                      "r6=%08lx r7=%08lx r8=%08lx r9=%08lx r10=%08lx r11=%08lx r12=%08lx\n",
                      (unsigned long)uc->uc_mcontext.arm_r0, (unsigned long)uc->uc_mcontext.arm_r1,
                      (unsigned long)uc->uc_mcontext.arm_r2, (unsigned long)uc->uc_mcontext.arm_r3,
                      (unsigned long)uc->uc_mcontext.arm_r4, (unsigned long)uc->uc_mcontext.arm_r5,
                      (unsigned long)uc->uc_mcontext.arm_r6, (unsigned long)uc->uc_mcontext.arm_r7,
                      (unsigned long)uc->uc_mcontext.arm_r8, (unsigned long)uc->uc_mcontext.arm_r9,
                      (unsigned long)uc->uc_mcontext.arm_r10, (unsigned long)uc->uc_mcontext.arm_fp,
                      (unsigned long)uc->uc_mcontext.arm_ip);
    if (length > 0)
        write(STDERR_FILENO, message, (size_t)length);

    dump_guest_stack((unsigned long)uc->uc_mcontext.arm_sp,
                     vita2native_env_str("VITA2NATIVE_DEBUG_CRASH_CODE_DUMP"));

    /* Optional guest-memory dump at crash: offsets are relative to the image. */
    trace_dump_ring();
    if (vita2native_env_flag("VITA2NATIVE_DEBUG_DUMP_MAPS"))
        dump_big_anon_mappings("crash");

    {
        const char *dump = vita2native_env_str("VITA2NATIVE_DEBUG_CRASH_DUMP");

        if (dump && g_main_image_rw) {
            const char *cursor = dump;

            while (*cursor) {
                char *end = NULL;
                unsigned long offset = strtoul(cursor, &end, 0);

                if (offset + 64 <= g_main_image_size)
                    dump_guest_words(g_main_image_rw + offset, 16);

                cursor = (*end == ',') ? end + 1 : end;
                if (!*cursor)
                    break;
            }
        }
    }

    dump_maps_around(info ? (unsigned long)info->si_addr : 0UL);

    {
        const char *code_dump = vita2native_env_str("VITA2NATIVE_DEBUG_CRASH_CODE_DUMP");

        if (code_dump && uc->uc_mcontext.arm_pc > 0x100) {
            unsigned long start = mapping_start((unsigned long)uc->uc_mcontext.arm_pc);

            if (start)
                dump_guest_bytes(code_dump, start, 0x400000);
        }
    }

    {
        const char *array_slot = vita2native_env_str("VITA2NATIVE_DEBUG_CRASH_DUMP_ARRAY");

        if (array_slot) {
            uint32_t array = 0;
            struct iovec local = { &array, sizeof(array) };
            struct iovec remote = { (void *)((uintptr_t)uc->uc_mcontext.arm_sp +
                                             strtoul(array_slot, NULL, 0)),
                                    sizeof(array) };

            if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) ==
                (ssize_t)sizeof(array)) {
                char message[128];
                int length = snprintf(message, sizeof(message),
                                      "vita2native: array[sp+%s] = %08" PRIx32 "\n",
                                      array_slot, array);

                if (length > 0)
                    write(STDERR_FILENO, message, (size_t)length);
                dump_guest_words(array, 16);

                {
                    uint32_t klass = 0;
                    uint32_t count = 0;
                    char name[64];
                    struct iovec ln = { name, sizeof(name) - 1 };
                    struct iovec rn;

                    local.iov_base = &klass;
                    remote.iov_base = (void *)(uintptr_t)array;
                    if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) ==
                        (ssize_t)sizeof(klass)) {
                        uint32_t name_ptr = 0;

                        local.iov_base = &name_ptr;
                        remote.iov_base = (void *)((uintptr_t)klass + 8);
                        if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) ==
                            (ssize_t)sizeof(name_ptr)) {
                            rn.iov_base = (void *)(uintptr_t)name_ptr;
                            rn.iov_len = sizeof(name) - 1;
                            if (process_vm_readv(getpid(), &ln, 1, &rn, 1, 0) > 0) {
                                name[sizeof(name) - 1] = '\0';
                                length = snprintf(message, sizeof(message),
                                                  "vita2native: array class %s\n", name);
                                if (length > 0)
                                    write(STDERR_FILENO, message, (size_t)length);
                            }
                        }
                    }

                    local.iov_base = &count;
                    remote.iov_base = (void *)((uintptr_t)array + 12);
                    if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) !=
                        (ssize_t)sizeof(count))
                        count = 0;

                    if (count > 32)
                        count = 32;

                    for (uint32_t i = 0; i < count; i++) {
                        uint32_t element = 0;
                        uint32_t field8 = 0;
                        uint32_t field0 = 0;
                        struct iovec le = { &element, sizeof(element) };
                        struct iovec re = { (void *)((uintptr_t)array + 16 + i * 4),
                                            sizeof(element) };

                        if (process_vm_readv(getpid(), &le, 1, &re, 1, 0) !=
                            (ssize_t)sizeof(element))
                            break;

                        if (element >= 0x1000) {
                            local.iov_base = &field8;
                            remote.iov_base = (void *)((uintptr_t)element + 8);
                            if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) !=
                                (ssize_t)sizeof(field8))
                                field8 = 0;

                            local.iov_base = &field0;
                            remote.iov_base = (void *)(uintptr_t)element;
                            if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) !=
                                (ssize_t)sizeof(field0))
                                field0 = 0;
                        }

                        length = snprintf(message, sizeof(message),
                                          "vita2native:   [%u] = %08" PRIx32
                                          " [0]=%08" PRIx32 " [+8]=%08" PRIx32 "\n",
                                          i, element, field0, field8);
                        if (length > 0)
                            write(STDERR_FILENO, message, (size_t)length);
                    }
                }
            }
        }
    }

    {
        /*
         * VITA2NATIVE_DEBUG_CRASH_DUMP_VEC=<offset from sp> dumps a growable pointer
         * vector whose {begin} lives at sp+offset. The image used by the
         * IL2CPP reflection code keeps {begin, end, capacity} at +4/+8/+0xc,
         * so the begin offset is the one to pass.
         */
        const char *vector_slot = vita2native_env_str("VITA2NATIVE_DEBUG_CRASH_DUMP_VEC");

        if (vector_slot) {
            unsigned long base = (unsigned long)uc->uc_mcontext.arm_sp +
                                 strtoul(vector_slot, NULL, 0);
            uint32_t begin = 0;
            uint32_t end = 0;

            if (read_guest_u32(base, &begin) && read_guest_u32(base + 4, &end)) {
                char message[192];
                uint32_t count = end > begin ? (end - begin) / 4 : 0;
                int length = snprintf(message, sizeof(message),
                                      "vita2native: vec[sp+%s] %08" PRIx32
                                      "..%08" PRIx32 " count=%" PRIu32 "\n",
                                      vector_slot, begin, end, count);

                if (length > 0)
                    write(STDERR_FILENO, message, (size_t)length);

                if (count > 48)
                    count = 48;

                for (uint32_t i = 0; i < count; i++) {
                    uint32_t element = 0;

                    if (!read_guest_u32((unsigned long)begin + i * 4, &element))
                        break;

                    length = snprintf(message, sizeof(message),
                                      "vita2native:   v[%" PRIu32 "] = %08" PRIx32 "\n", i,
                                      element);
                    if (length > 0)
                        write(STDERR_FILENO, message, (size_t)length);

                    if (element >= 0x1000)
                        dump_guest_words(element, 8);
                }
            }
        }
    }

    /* The first argument often points at the structure being processed. */
    dump_guest_words((unsigned long)uc->uc_mcontext.arm_r0, 32);
    if (uc->uc_mcontext.arm_r1)
        dump_guest_words((unsigned long)uc->uc_mcontext.arm_r1 - 8, 8);
    dump_guest_words((unsigned long)uc->uc_mcontext.arm_sp, 64);

    {
        void *frames[24];
        int count = backtrace(frames, (int)ARRAY_SIZE(frames));

        backtrace_symbols_fd(frames, count, STDERR_FILENO);
    }

    /* Optional: let the kernel write a core for post-mortem analysis.  Returning
       from the handler retries the faulting instruction with SIG_DFL, which
       produces the core without needing to unblock the signal here. */
    if (vita2native_env_flag("VITA2NATIVE_DEBUG_CRASH_CORE")) {
        struct sigaction dfl;

        memset(&dfl, 0, sizeof(dfl));
        dfl.sa_handler = SIG_DFL;
        sigaction(signal, &dfl, NULL);
        return;
    }

    _exit(128 + signal);
}

static void debug_sample_handler(int signal, siginfo_t *info, void *context)
{
    ucontext_t *uc = context;
    char message[256];
    int length;
    void *frames[24];
    int count;

    (void)signal;
    (void)info;

    length = snprintf(message, sizeof(message),
                      "vita2native: sample tid=%ld pc=0x%08lx lr=0x%08lx sp=0x%08lx "
                      "fp=0x%08lx\n",
                      (long)syscall(SYS_gettid), (unsigned long)uc->uc_mcontext.arm_pc,
                      (unsigned long)uc->uc_mcontext.arm_lr,
                      (unsigned long)uc->uc_mcontext.arm_sp,
                      (unsigned long)uc->uc_mcontext.arm_fp);
    if (length > 0)
        write(STDERR_FILENO, message, (size_t)length);

    count = backtrace(frames, (int)ARRAY_SIZE(frames));
    backtrace_symbols_fd(frames, count, STDERR_FILENO);
}

/*
 * `kill -USR2 <pid>` writes the next presented frame to screenshot-<frame>.bmp.
 * Only a flag is raised here; the frame is written from the present path, where
 * a complete frame exists and GL and file I/O are safe.
 */
static void screenshot_signal_handler(int signal)
{
    (void)signal;
    SceDisplay_request_screenshot();
}

static void install_guest_signal_handlers(void)
{
    static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT };
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_sigaction = guest_signal_handler;
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);

    for (size_t i = 0; i < ARRAY_SIZE(signals); i++)
        sigaction(signals[i], &action, NULL);

    /* `kill -USR2 <pid>` captures the next frame, whatever the backend. */
    {
        struct sigaction shot;

        memset(&shot, 0, sizeof(shot));
        shot.sa_handler = screenshot_signal_handler;
        shot.sa_flags = SA_RESTART;
        sigemptyset(&shot.sa_mask);
        sigaction(SIGUSR2, &shot, NULL);
    }

    /* `kill -USR1 <tid>` samples one thread's PC and call stack. */
    if (vita2native_env_flag("VITA2NATIVE_DEBUG_SAMPLE")) {
        struct sigaction sample;

        memset(&sample, 0, sizeof(sample));
        sample.sa_sigaction = debug_sample_handler;
        sample.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&sample.sa_mask);
        sigaction(SIGUSR1, &sample, NULL);
    }
}
#endif

static bool g_headless;
static HostGpuDevice g_device;

static int host_init(void)
{
    HostGpuConfig gpu_config = { 960, 544, g_headless };
    int ret;

    /*
     * SDL creates the window first: the GL layer builds its EGL display on the
     * native handle SDL reports, so the window has to exist before the device.
     * SceDisplay_init owns the vblank epoch and the video layer, which must
     * also be up before any guest thread renders.
     */
    ret = SceDisplay_init(NULL);
    if (ret != 0)
        return ret;

    g_device = host_gpu_create(&gpu_config);
    if (!g_device)
        return -1;
    LOG("GPU: %s", host_gpu_description(g_device));

    /* Init modules */
    ret = SceSysmem_init(g_device);
    if (ret != 0)
        return ret;
    ret = SceLibKernel_init();
    if (ret != 0)
        return ret;
    ret = SceFios2_init();
    if (ret != 0)
        return ret;
    ret = SceSqlite_init();
    if (ret != 0)
        return ret;
    ret = SceKernelThreadMgr_init();
    if (ret != 0)
        return ret;
    ret = SceKernelSync_init();
    if (ret != 0)
        return ret;
    ret = SceProcessmgr_init();
    if (ret != 0)
        return ret;
    ret = SceGxm_init(g_device);
    if (ret != 0)
        return ret;
    ret = SceCtrl_init();
    if (ret != 0)
        return ret;
    ret = SceTouch_init();
    if (ret != 0)
        return ret;
    ret = SceAudio_init();
    if (ret != 0)
        return ret;
    ret = SceAudiodec_init();
    if (ret != 0)
        return ret;
    ret = SceAtrac_init();
    if (ret != 0)
        return ret;

    return 0;
}

static void host_finish(void)
{
    SceGxm_finish();
    SceDisplay_finish();
    SceAtrac_finish();
    SceAudiodec_finish();
    SceAudio_finish();
    SceKernelSync_finish();
    SceKernelThreadMgr_finish();
    SceProcessmgr_finish();
    SceSqlite_finish();
}

static int launch(SceKernelThreadEntry entry)
{
    int ret;

    LOG("Entering SceKernelThreadMgr...");

    ret = SceKernelThreadMgr_main_entry(entry, 0, NULL);

    LOG("SceKernelThreadMgr returned...");

    host_finish();

    LOG("Process finished! Returned: %d", ret);

    return ret;
}

static void create_storage_paths(void)
{
    char dump_dir[PATH_MAX];
    char shader_dir[PATH_MAX];

    mkdir(v2n_storage_root(), 0755);
    if (v2n_storage_path(dump_dir, sizeof(dump_dir), "dump") == 0)
        mkdir(dump_dir, 0755);
    if (v2n_storage_path(shader_dir, sizeof(shader_dir), "dump/shader") == 0)
        mkdir(shader_dir, 0755);
}

/*
 * app0: is either the directory containing the executable or a directory
 * populated from the VPK. Returns 0 on success.
 */
static int prepare_app_dir(const char *exe_path, char *out, size_t out_size)
{
    const char *slash;
    size_t len;

    if (vpk_is_archive(exe_path)) {
        if (v2n_storage_path(out, out_size, "app0") != 0)
            return -1;
        return vpk_extract(exe_path, out);
    }

    slash = strrchr(exe_path, '/');
    if (!slash) {
        if (snprintf(out, out_size, ".") >= (int)out_size)
            return -1;
        return 0;
    }

    len = (size_t)(slash - exe_path);
    if (len == 0)
        len = 1; /* executable in the filesystem root */

    if (snprintf(out, out_size, "%.*s", (int)len, exe_path) >= (int)out_size)
        return -1;

    return 0;
}

int main(int argc, char *argv[])
{
    char default_exe[PATH_MAX];
    const char *exe_path = NULL;
    char app_dir[PATH_MAX];
    time_t now;
    char timestr[32];
    Jit jit;
    void *entry;
    LoadedModuleInfo main_info;
    int ret;

#if defined(__GLIBC__)
    /* Keep the 32-bit address space and RSS in check on handhelds. This used
       to be a launcher setting (MALLOC_ARENA_MAX=2). */
    mallopt(M_ARENA_MAX, 2);
#endif

    vita2native_settings_check();

    /*
     * A write to a peer-closed socket must fail with EPIPE for the guest, not
     * terminate the process: the guest signal handlers do not cover SIGPIPE,
     * and sceNetSend, HTTP and TLS all reach the same host send().
     */
    signal(SIGPIPE, SIG_IGN);

    /*
     * Arguments are handled before VITA2NATIVE_CLI_ENV_DUMP: an explicit --help must
     * win over an environment variable, and both exit before any host service,
     * so neither needs a display.
     */
    {
        CliOptions cli;
        const char *cli_error = NULL;

        switch (cli_parse(argc, argv, &cli, &cli_error)) {
        case CLI_HELP:
            cli_print_usage(stdout, argv[0]);
            return 0;
        case CLI_HELP_SETTINGS:
            vita2native_settings_help();
            return 0;
        case CLI_VERSION:
            cli_print_version(stdout);
            return 0;
        case CLI_ERROR:
            fprintf(stderr, "vita2native: %s\n\n", cli_error);
            cli_print_usage(stderr, argv[0]);
            return 2;
        case CLI_RUN:
            break;
        }

        g_headless = cli.headless;
        if (cli.exe_path)
            exe_path = cli.exe_path;
        else if (v2n_storage_path(default_exe, sizeof(default_exe), "executable") == 0)
            exe_path = default_exe;
        else
            fatal_error("Storage path is too long.", "Check paths.storage in launcher.toml.");
    }

    if (vita2native_env_flag("VITA2NATIVE_CLI_ENV_DUMP")) {
        vita2native_settings_dump();
        return 0;
    }

    /* Offscreen unless a display server is there to present to. SDL decides
       which video driver to use; this only avoids initialising video at all on
       a machine with no display, where the guest still renders and BMP capture
       still works. A DRM card is a display with no server in front of it
       (KMSDRM), so it counts. */
    if (!g_headless && !getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY") &&
        access("/dev/dri/card0", R_OK | W_OK) != 0)
        g_headless = true;

    create_storage_paths();

    if (prepare_app_dir(exe_path, app_dir, sizeof(app_dir)) != 0)
        fatal_error("Could not prepare the application directory.", exe_path);

#if defined(__arm__)
    check_host_cpu();
    install_guest_signal_handlers();
#endif

    if (host_fs_init(v2n_storage_root(), app_dir) != 0)
        fatal_error("Could not initialize the Vita filesystem.", "Check the storage directory.");

    /* Initialize netlog */
    netlog_init();

    log_set_storage_root(v2n_storage_root());
    log_init(LOG_DEVICE_STDERR | LOG_DEVICE_NETLOG);

    LOG("%s", VITA2NATIVE_VERSION_STRING);

    now = time(NULL);
    strftime(timestr, sizeof(timestr), "%c", localtime(&now));
    LOG("Starting at %s", timestr);

    v2n_overlay_init(exe_path);

    if (host_init() != 0)
        fatal_error("Could not initialize the host services.", "Check the log for details.");

    /*
     * The firmware loads the main executable first (which publishes the process
     * parameters) and then its user modules. Follow that order: libc.suprx and
     * Unity read the process parameter block while they initialise.
     */
    ret = load_file_info(&jit, exe_path, &entry, &main_info);
    if (ret == 0) {
        void *process_param = load_find_export_var(&main_info, 0x70FBA1E7 /* NID_PROCESS_PARAM */);

        if (process_param) {
            LOG("Main executable process param at %p", process_param);
            SceProcessmgr_set_process_param(process_param);

            if (vita2native_env_flag("VITA2NATIVE_DEBUG_TRACE_PROCESS_PARAM")) {
                const uint32_t *words = process_param;

                for (unsigned i = 0; i < 40; i += 8)
                    LOG("process_param[%02u] %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                        " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32,
                        i, words[i], words[i + 1], words[i + 2], words[i + 3], words[i + 4],
                        words[i + 5], words[i + 6], words[i + 7]);

                if (words[11]) {
                    const uint32_t *libc = (const uint32_t *)(uintptr_t)words[11];

                    for (unsigned i = 0; i < 80; i += 8)
                        LOG("libc_param[%02u] %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                            " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32,
                            i, libc[i], libc[i + 1], libc[i + 2], libc[i + 3], libc[i + 4],
                            libc[i + 5], libc[i + 6], libc[i + 7]);
                }
            }
        }

        /* Load and start the user modules the executable depends on. */
        SceModulemgr_register_main_module(&main_info);
        if (SceModulemgr_load_app_modules() > 0) {
            SceModulemgr_repatch_modules();
            SceModulemgr_start_modules();
        }
        /*
         * Debug helpers:
         *   VITA2NATIVE_LOADER_PATCH_BKPT=<offset>   plant `udf #0` in the image
         *   VITA2NATIVE_LOADER_PATCH=<off>=<hex16>,...  patch 16-bit instructions
         * Both help inspect guest state without a writable JIT mapping.
         */
        const char *breakpoint = vita2native_env_str("VITA2NATIVE_LOADER_PATCH_BKPT");
        const char *patch_list = vita2native_env_str("VITA2NATIVE_LOADER_PATCH");

        /* The image is mapped at its Vita address rather than into a separate
           JIT buffer, so `jit` is empty here; the debug patching helpers have to
           work off the image itself. */
        g_main_image_rw = (uintptr_t)main_info.code_rw;
        g_main_image_size = image_code_end(&main_info, (uintptr_t)main_info.code_rx);

        /* VITA2NATIVE_DEBUG_DUMP_MAIN_CODE=<path> writes the relocated main image. */
        {
            const char *dump_path = vita2native_env_str("VITA2NATIVE_DEBUG_DUMP_MAIN_CODE");

            if (dump_path && g_main_image_rw && g_main_image_size) {
                FILE *file = fopen(dump_path, "wb");

                if (file) {
                    fwrite((const void *)g_main_image_rw, 1, g_main_image_size, file);
                    fclose(file);
                    LOG("Dumped main image code to %s (%zu bytes)", dump_path,
                        g_main_image_size);
                }
            }
        }

#if defined(__arm__)
        /*
         * VITA2NATIVE_DEBUG_TRACE_TARGET=<vita address>[,<address>...] records the
         * arguments of every call to the given functions. Useful for the
         * allocator entry points, which are only reachable through
         * movw/movt/blx sequences.
         */
        {
            const char *targets = vita2native_env_str("VITA2NATIVE_DEBUG_TRACE_TARGET");

            LOG("Trace: env=%s rx=%p rw=%p", targets ? targets : "(unset)",
                main_info.code_rx, main_info.code_rw);

            if (targets && g_main_image_rw) {
                size_t stub_cursor =
                    (image_code_end(&main_info, (uintptr_t)main_info.code_rx) + 3) & ~(size_t)3;
                const char *cursor = targets;

                while (*cursor) {
                    char *target_end = NULL;
                    unsigned long target = strtoul(cursor, &target_end, 0);

                    install_target_trace(&main_info, g_main_image_size, (uint32_t)target,
                                         &stub_cursor);
                    cursor = (*target_end == ',') ? target_end + 1 : target_end;
                    if (!*cursor)
                        break;
                }
            }
        }
#endif

        if (breakpoint && g_main_image_rw) {
            unsigned long offset = strtoul(breakpoint, NULL, 0);

            if (offset + 2 <= g_main_image_size) {
                const uint16_t udf = 0xde00;
                uint8_t *image = (uint8_t *)g_main_image_rw;

                memcpy(image + offset, &udf, sizeof(udf));
                __builtin___clear_cache((char *)image, (char *)image + g_main_image_size);
                LOG("Patched guest code at 0x%llx with udf #0", (unsigned long long)offset);
            } else {
                LOG("Breakpoint offset 0x%llx is outside the image (0x%zx bytes)",
                    (unsigned long long)offset, g_main_image_size);
            }
        }

        if (patch_list && g_main_image_rw) {
            const char *cursor = patch_list;

            while (*cursor) {
                char *end = NULL;
                unsigned long offset = strtoul(cursor, &end, 0);

                if (!end || *end != '=') {
                    LOG("VITA2NATIVE_LOADER_PATCH: expected <offset>=<value> in \"%s\"", cursor);
                    break;
                }

                unsigned long value = strtoul(end + 1, &end, 16);

                if (offset + 2 <= g_main_image_size) {
                    const uint16_t halfword = (uint16_t)value;

                    memcpy((uint8_t *)g_main_image_rw + offset, &halfword, sizeof(halfword));
                    LOG("Patched guest code at 0x%llx with 0x%04lx",
                        (unsigned long long)offset, value);
                }

                cursor = (*end == ',') ? end + 1 : end;
                if (!*cursor)
                    break;
            }

            __builtin___clear_cache((char *)g_main_image_rw,
                                    (char *)g_main_image_rw + g_main_image_size);
        }

        LOG("Launching PlayStation Vita executable!");

#if defined(__arm__)
        /* Snapshot the host mappings before any guest code runs, so heap
           regions created by the title can be told apart from ours. */
        if (vita2native_env_flag("VITA2NATIVE_DEBUG_DUMP_MAPS")) {
            dump_maps_around(0);
            dump_big_anon_mappings("prelaunch");
        }
#endif

        /* Jump to Vita's executable entrypoint */
        ret = launch(entry);

        LOG("Returned from launch with result: %d", ret);

        /* Close the JIT */
        ret = jitClose(&jit);
        LOG("jitClose() returned: 0x%x", ret);
    } else {
        char message[PATH_MAX + 64];

        snprintf(message, sizeof(message), "Make sure to place it at '%s'", exe_path);
        fatal_error("Error loading PlayStation Vita executable.", message);
    }

    return 0;
}

void NORETURN fatal_error(const char *message, const char *detail)
{
    LOG("%s %s", message, detail);
    fprintf(stderr, "vita2native: %s: %s\n", message, detail);
    fflush(stderr);
    exit(1);
}
