#include "import_trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "arm-encode.h"
#include "log.h"
#include "modules/SceKernelThreadMgr.h"
#include "settings.h"

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

#define THUNK_SLOT 64
#define THUNK_SLOTS 65536

/* Enough for the whole import surface of a large title, and cheap to look at. */
static uint8_t *g_thunks;
static unsigned g_thunk_count;
static uint64_t g_trace_start_ns;
static double g_trace_after;

static int trace_enabled(void)
{
    static int enabled = -1;

    if (enabled < 0)
        enabled = vita2native_env_flag("VITA2NATIVE_DEBUG_TRACE_IMPORTS");
    return enabled;
}

int import_trace_enabled(void)
{
    return trace_enabled();
}

static uint64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* String arguments are worth naming: a title that sits in a lookup loop shows
   up as one repeated key, which says what it is waiting for. */
#define NID_STRCASECMP 0x184C4B07

/* An engine that runs its flow as one thread per job is invisible at the API
   level: the job bodies make no imports. sceKernelStartThread carries the
   engine's job object, and that object's vtable slot 2 is the body, so logging
   both names each task in the order it runs. */
#define NID_START_THREAD 0xF08DE149

/* The trace reads guest memory from a thunk, so a guess that lands on an
   unmapped page must fail cleanly instead of faulting: sceKernelStartThread's
   argp is a job object in some engines and a plain byte count in others, and
   treating the latter as a pointer produced exactly that. */
static bool guest_read(uint32_t address, void *out, size_t size)
{
    struct iovec local = { out, size };
    struct iovec remote = { (void *)(uintptr_t)address, size };

    if (address < 0x1000)
        return false;

    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)size;
}

static uint32_t guest_word(uint32_t address)
{
    uint32_t value = 0;

    guest_read(address, &value, sizeof(value));
    return value;
}

static char g_last_key[128];

static const char *guest_cstr(uint32_t address, char *buffer, size_t size)
{
    size_t i = 0;

    if (address < 0x1000) {
        buffer[0] = '\0';
        return buffer;
    }

    while (i + 1 < size) {
        char c;

        if (!guest_read(address + i, &c, sizeof(c)))
            break;
        if (!c)
            break;
        buffer[i++] = (c >= 32 && c < 127) ? c : '.';
    }
    buffer[i] = '\0';

    return buffer;
}

/*
 * Called from guest context, so it must not touch guest state: the thunk saves
 * r0-r3/r12/lr around it and restores them before jumping to the real import.
 */
void import_trace_hit(uint32_t nid, uint32_t call_site, const uint32_t *frame)
{
    double seconds;
    VitaThreadInfo *ti;

    if (!g_trace_start_ns)
        g_trace_start_ns = now_ns();

    seconds = (double)(now_ns() - g_trace_start_ns) / 1e9;
    if (g_trace_after > 0.0 && seconds < g_trace_after)
        return;

    ti = SceKernelThreadMgr_get_thread_info();

    if (nid == NID_START_THREAD) {
        uint32_t argp = frame[2];
        uint32_t object = guest_word(argp);
        uint32_t vtable = guest_word(object);
        uint32_t body = guest_word(vtable + 8);

        LOG("import +%.3f thid=0x%x start thread=0x%x object=0x%x vtable=0x%x body=0x%x from 0x%08x",
            seconds, ti ? (unsigned)ti->uid : 0u, (unsigned)frame[0], (unsigned)object,
            (unsigned)vtable, (unsigned)body, (unsigned)call_site);
        return;
    }

    if (nid == NID_STRCASECMP) {
        char key[128];

        guest_cstr(frame[1], key, sizeof(key));
        if (strcmp(key, g_last_key) == 0)
            return;
        snprintf(g_last_key, sizeof(g_last_key), "%s", key);
        LOG("import +%.3f thid=0x%x strcasecmp key=\"%s\" from 0x%08x", seconds,
            ti ? (unsigned)ti->uid : 0u, key, (unsigned)call_site);
        return;
    }

    LOG("import +%.3f thid=0x%x nid=0x%08x from 0x%08x a0=0x%08x a1=0x%08x a2=0x%08x a3=0x%08x",
        seconds, ti ? (unsigned)ti->uid : 0u, (unsigned)nid, (unsigned)call_site,
        (unsigned)frame[0], (unsigned)frame[1], (unsigned)frame[2], (unsigned)frame[3]);
}

static uint8_t *thunk_page(void)
{
    static uint8_t *page;
    static unsigned used;

    if (!page) {
        page = mmap(NULL, THUNK_SLOTS * THUNK_SLOT, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) {
            LOG("import trace: could not map a thunk page");
            page = NULL;
            return NULL;
        }
        LOG("import trace: thunk page at %p (%d slots)", (void *)page, THUNK_SLOTS);
    }

    if (used + THUNK_SLOT > THUNK_SLOTS * THUNK_SLOT) {
        LOG("import trace: thunk page exhausted");
        return NULL;
    }

    used += THUNK_SLOT;
    return page + used - THUNK_SLOT;
}

/* A resolved import jumps to its host implementation; an unresolved one is
   traced and then returns the loader's error, which is how a title that calls
   into a missing export shows up at all. */
uintptr_t import_trace_wrap_missing(uint32_t nid, uint32_t error)
{
    static uintptr_t error_stub;

    if (!trace_enabled())
        return 0;

    if (!error_stub) {
        uint8_t *stub = thunk_page();
        uint32_t *code;

        if (!stub)
            return 0;

        code = (uint32_t *)stub;
        *code++ = arm_encode_movw(0, (uint16_t)error);
        *code++ = arm_encode_movt(0, (uint16_t)(error >> 16));
        *code++ = arm_encode_bx(14);
        __builtin___clear_cache((char *)stub, (char *)stub + THUNK_SLOT);
        error_stub = (uintptr_t)stub;
    }

    return import_trace_wrap(nid, error_stub);
}

uintptr_t import_trace_wrap(uint32_t nid, uintptr_t target)
{
    uint8_t *slot;
    uint32_t *code;

    if (!trace_enabled())
        return target;

    if (g_trace_after == 0.0) {
        const char *value = vita2native_env_str("VITA2NATIVE_DEBUG_TRACE_IMPORTS_AFTER");

        g_trace_after = (value && value[0]) ? strtod(value, NULL) : 0.0;
    }

    if (g_thunk_count == 0)
        g_trace_start_ns = now_ns();

    slot = thunk_page();
    if (!slot)
        return target;

    /*
     * push {r0-r3, r12, lr}
     * movw r0, #nid / movt r0, #nid
     * mov  r1, lr
     * movw r12, #import_trace_hit / movt r12, #...
     * blx  r12
     * pop  {r0-r3, r12, lr}
     * movw r12, #target / movt r12, #...
     * bx   r12
     */
    code = (uint32_t *)slot;
    *code++ = 0xE92D500Fu;                       /* push  {r0-r3, r12, lr} */
    *code++ = arm_encode_movw(0, (uint16_t)nid); /* movw  r0, nid */
    *code++ = arm_encode_movt(0, (uint16_t)(nid >> 16));
    *code++ = 0xE1A0100Eu;                       /* mov   r1, lr */
    *code++ = 0xE1A0200Du;                       /* mov   r2, sp (saved r0-r3) */
    *code++ = arm_encode_movw(12, (uint16_t)(uintptr_t)&import_trace_hit);
    *code++ = arm_encode_movt(12, (uint16_t)((uintptr_t)&import_trace_hit >> 16));
    *code++ = 0xE12FFF3Cu;                       /* blx   r12 */
    *code++ = 0xE8BD500Fu;                       /* pop   {r0-r3, r12, lr} */
    *code++ = arm_encode_movw(12, (uint16_t)target);
    *code++ = arm_encode_movt(12, (uint16_t)(target >> 16));
    *code++ = 0xE12FFF1Cu;                       /* bx    r12 */

    __builtin___clear_cache((char *)slot, (char *)slot + THUNK_SLOT);

    g_thunk_count++;

    return (uintptr_t)slot;
}
