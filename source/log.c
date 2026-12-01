#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "log.h"
#include "netlog.h"
#include "settings.h"
#include "util.h"

static Mutex g_log_mutex;
static uint32_t g_device_mask;

/* VITA2NATIVE_DEBUG_LOG_TIME prefixes every line with seconds since the first
   line. Correlating a stall with the events before it needs relative time;
   without it the log only shows ordering. */
static int g_log_time_enabled = -1;
static uint64_t g_log_time_base_ns;

static size_t log_time_prefix(char *buf, size_t size)
{
    uint64_t now;
    double seconds;

    if (g_log_time_enabled < 0)
        g_log_time_enabled = vita2native_env_flag("VITA2NATIVE_DEBUG_LOG_TIME");
    if (!g_log_time_enabled)
        return 0;

    now = host_monotonic_ns();
    if (!g_log_time_base_ns)
        g_log_time_base_ns = now;
    seconds = (double)(now - g_log_time_base_ns) / 1e9;

    return (size_t)snprintf(buf, size, "[%9.3f] ", seconds);
}

static char log_file_path[PATH_MAX] = "storage/log.txt";

void log_set_storage_root(const char *root)
{
    if (!root || !root[0])
        root = "storage";
    snprintf(log_file_path, sizeof(log_file_path), "%s/log.txt", root);
}

void file_log(const char *str)
{
    FILE *fp;

    fp = fopen(log_file_path, "a");
    if (!fp)
        return;

    fputs(str, fp);
    fputc('\n', fp);

    fclose(fp);
}

void log_init(uint32_t device_mask)
{
    mutexInit(&g_log_mutex);
    g_device_mask = device_mask;
}

void log_print(const char *str)
{
    const size_t len = strlen(str);
    char prefix[32];
    size_t prefix_len;

    mutexLock(&g_log_mutex);

    prefix_len = log_time_prefix(prefix, sizeof(prefix));

    if (g_device_mask & LOG_DEVICE_STDERR) {
        if (prefix_len)
            host_debug_string(prefix, prefix_len);
        host_debug_string(str, len);
        host_debug_string("\n", 1);
    }

    if (g_device_mask & LOG_DEVICE_NETLOG) {
        netlog_write(str, len);
        netlog_write("\n", 1);
    }

    if (g_device_mask & LOG_DEVICE_FILE) {
        char line[1024];

        snprintf(line, sizeof(line), "%s%s", prefix_len ? prefix : "", str);
        file_log(line);
    }

    mutexUnlock(&g_log_mutex);
}

void log_printf(const char *restrict format, ...)
{
    char buf[512];
    va_list argptr;

    va_start(argptr, format);
    vsnprintf(buf, sizeof(buf), format, argptr);
    va_end(argptr);

    log_print(buf);
}
